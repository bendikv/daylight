#include "sdkconfig.h"
#include "sd_card.h"
#include "lang.h"
#include "events.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "driver/sdmmc_host.h"
#else
#include "board.h"
#include "crashlog.h"
#include "io_wake.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io_interface.h"
#include "esp_lcd_io_spi.h"
#include "esp_rom_gpio.h"
#include "soc/spi_periph.h"
#endif
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "sd_protocol_defs.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ff.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sdmmc_cmd.h"
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { SD_SAFE_KHZ = 4000, RATE_SECTOR = 512, RATE_BURST = 8, RATE_SPAN = 128 };
_Static_assert(RATE_SPAN % RATE_BURST == 0, "The card sample uses complete bursts");

static SemaphoreHandle_t bus_lock, volume_lock;
static portMUX_TYPE info_guard = portMUX_INITIALIZER_UNLOCKED;
static sd_info_t info = {.state=SD_UNKNOWN, .generation=1, .detail=N_("Checking card")};
static sdmmc_card_t card;
static BYTE drive = FF_DRV_NOT_USED;
static char volume[3];
static FATFS *fs;
static atomic_uint_fast32_t write_revision;
static bool detected_fault, verify_media;
static bool qualifying_rate;
#ifdef CONFIG_DAYLIGHT_EMODOT
static int slot = -1;
#else
static i2c_master_dev_handle_t pmic, expander;
static sdspi_dev_handle_t slot = -1;
static uint32_t mounted_cid[4];
static esp_lcd_panel_io_handle_t raw_lcd;
static esp_lcd_panel_io_t lcd_io;
#endif

static void publish(sd_state_t state, const char *detail, bool new_generation)
{
    portENTER_CRITICAL(&info_guard);
    if (new_generation) ++info.generation;
    info.state = state;
    strlcpy(info.detail, detail, sizeof(info.detail));
    if (state == SD_MOUNTED || state == SD_UNSUPPORTED) {
        info.serial = (uint32_t)card.cid.serial;
        info.capacity_bytes = (uint64_t)card.csd.capacity * card.csd.sector_size;
    } else {
        info.serial = 0;
        info.capacity_bytes = 0;
    }
    portEXIT_CRITICAL(&info_guard);
    events_post(EVENT_CARD);
}

void sd_card_status(sd_info_t *out)
{
    portENTER_CRITICAL(&info_guard);
    *out = info;
    portEXIT_CRITICAL(&info_guard);
}

uint32_t sd_card_write_revision(void)
{
    return (uint32_t)atomic_load_explicit(&write_revision, memory_order_relaxed);
}

#ifdef CONFIG_DAYLIGHT_EMODOT
/* VIEWESMART EMO-Dot 1.8: schematic V2.1 and image/pin_de.png agree.
   Do not reuse the sample project's SD macros: GPIO38 belongs to I2S.
   No card switch or independent SD power. In native SD mode a newly
   inserted card cannot respond to the selected card's CMD13 or accept
   data until we enumerate it under a fresh generation. */
static bool media_present(void)
{
    return slot >= 0 && !detected_fault && sdmmc_get_status(&card) == ESP_OK;
}

static esp_err_t sd_command(int handle, sdmmc_command_t *cmd)
{
    if (verify_media && detected_fault) return ESP_ERR_INVALID_STATE;
    if (verify_media && SCF_CMD(cmd->flags) == SCF_CMD_ADTC && !(cmd->flags & SCF_CMD_READ))
        atomic_fetch_add_explicit(&write_revision, 1, memory_order_relaxed);
    esp_err_t err = sdmmc_host_do_transaction(handle, cmd);
    /* Native SDMMC reports response errors separately from host errors. */
    if (verify_media && !qualifying_rate && (err != ESP_OK || cmd->error != ESP_OK)) {
        detected_fault = true;
        publish(SD_FAULT, N_("Card I/O failed or media changed"), true);
    }
    return err;
}

static esp_err_t attach_card(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_1BIT | SDMMC_HOST_FLAG_DEINIT_ARG;
    host.max_freq_khz = SD_SAFE_KHZ;
    host.do_transaction = sd_command;
    const sdmmc_slot_config_t pins = {
        .clk = GPIO_NUM_9, .cmd = GPIO_NUM_10, .d0 = GPIO_NUM_3, .width = 1,
        .d1 = GPIO_NUM_NC, .d2 = GPIO_NUM_NC, .d3 = GPIO_NUM_NC,
        .d4 = GPIO_NUM_NC, .d5 = GPIO_NUM_NC, .d6 = GPIO_NUM_NC, .d7 = GPIO_NUM_NC,
        .cd = SDMMC_SLOT_NO_CD, .wp = SDMMC_SLOT_NO_WP,
    };
    esp_err_t err = sdmmc_host_init();
    if (err != ESP_OK) return err;
    slot = host.slot;
    err = sdmmc_host_init_slot(slot, &pins);
    if (err != ESP_OK) return err;
    err = sdmmc_card_init(&host, &card);
    if (err == ESP_ERR_TIMEOUT) return ESP_ERR_NOT_FOUND;
    if (err == ESP_OK && (!card.is_mem || !card.csd.capacity || card.csd.sector_size != RATE_SECTOR))
        return ESP_ERR_NOT_SUPPORTED;
    return err;
}
#else
static bool reg_update(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask, uint8_t bits)
{
    uint8_t before;
    if (!dev || i2c_master_transmit_receive(dev, &reg, 1, &before, 1, 40) != ESP_OK) return false;
    uint8_t bytes[] = {reg, (before & ~mask) | bits};
    return bytes[1] == before || i2c_master_transmit(dev, bytes, sizeof(bytes), 40) == ESP_OK;
}

static bool slot_power(bool enabled)
{
    board_pin_lock();
    bool ok = (!enabled || reg_update(pmic, 0x95, 0x1f, 28)) &&
              reg_update(pmic, 0x90, 0x08, enabled ? 8 : 0);
    board_pin_unlock();
    return ok;
}

// U11 switch closes to ground. Its pullup is on system 3V3, independent of ALDO4.
static int presence(void)
{
    uint8_t reg = 0, value;
    if (!expander || i2c_master_transmit_receive(expander, &reg, 1, &value, 1, 40) != ESP_OK) return -1;
    return (value & 0x10) == 0;
}

static esp_err_t raw_cid(int handle, uint32_t out[4])
{
    sdmmc_command_t cmd = {.opcode=MMC_SEND_CID, .flags=SCF_CMD_READ | SCF_CMD_ADTC,
                           .data=out, .datalen=16, .timeout_ms=400};
    return sdspi_host_do_transaction(handle, &cmd);
}

static esp_err_t sd_command(int handle, sdmmc_command_t *cmd)
{
    if (xSemaphoreTakeRecursive(bus_lock, pdMS_TO_TICKS(1500)) != pdTRUE) return ESP_ERR_TIMEOUT;
    // LCD CS is already high and GPIO35 was released by the last LCD transaction.
    // The pinned SDSPI driver clocks the final 0xff byte with card CS high.
    esp_err_t err = ESP_OK;
    if (verify_media && (detected_fault || presence() != 1)) err = ESP_ERR_NOT_FOUND;
    if (verify_media && err == ESP_OK && SCF_CMD(cmd->flags) == SCF_CMD_ADTC) {
        uint32_t cid[4];
        if (raw_cid(handle, cid) != ESP_OK || memcmp(cid, mounted_cid, sizeof(cid))) err = ESP_ERR_INVALID_STATE;
    }
    if (err == ESP_OK) {
        /* A partially failed write can change metadata too. All FatFs writers
           use this path, including apps sharing the Files volume lock. */
        if (verify_media && SCF_CMD(cmd->flags) == SCF_CMD_ADTC && !(cmd->flags & SCF_CMD_READ))
            atomic_fetch_add_explicit(&write_revision, 1, memory_order_relaxed);
        err = sdspi_host_do_transaction(handle, cmd);
    }
    if (verify_media && err != ESP_OK && !detected_fault && !qualifying_rate) {
        detected_fault = true;
        publish(SD_FAULT, N_("Card I/O failed or media changed"), true);
    }
    xSemaphoreGiveRecursive(bus_lock);
    return err;
}

static esp_err_t read_cid(uint32_t out[4])
{
    sdmmc_command_t cmd = {.opcode=MMC_SEND_CID, .flags=SCF_CMD_READ | SCF_CMD_ADTC,
                           .data=out, .datalen=16, .timeout_ms=400};
    return sd_command(slot, &cmd);
}

static bool media_present(void)
{
    uint32_t current[4];
    return presence() == 1 && read_cid(current) == ESP_OK && !memcmp(current, mounted_cid, sizeof(current));
}

static esp_err_t attach_card(void)
{
    if (!slot_power(true)) return ESP_FAIL;
    vTaskDelay(pdMS_TO_TICKS(30));
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = BSP_LCD_SPI_NUM;
    dev.gpio_cs = BSP_SD_SPI_CS;
    esp_err_t err = sdspi_host_init_device(&dev, &slot);
    if (err != ESP_OK) return err;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = slot;
    host.max_freq_khz = SD_SAFE_KHZ;
    host.command_timeout_ms = 500;
    host.do_transaction = sd_command;
    err = sdmmc_card_init(&host, &card);
    if (err != ESP_OK) return err;
    return read_cid(mounted_cid);
}
#endif

static uint32_t sector_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

static const char *boot_signature(const uint8_t *b)
{
    if (b[510] != 0x55 || b[511] != 0xaa) return NULL;
    if (!memcmp(b+3, "EXFAT   ", 8)) return "exFAT";
    if (!memcmp(b+3, "NTFS    ", 8)) return "NTFS";
    if (!memcmp(b+82, "FAT32   ", 8)) return "FAT32";
    if (!memcmp(b+54, "FAT16   ", 8)) return "FAT16";
    if (!memcmp(b+54, "FAT12   ", 8)) return "FAT12";
    return NULL;
}

static void diagnose_volume(char *detail, size_t capacity)
{
    uint8_t b[512];
    strlcpy(detail, N_("Unrecognized filesystem"), capacity);
    if (card.csd.sector_size != sizeof(b) || sdmmc_read_sectors(&card, b, 0, 1) != ESP_OK) return;
    const char *sig = boot_signature(b);
    if (!sig && b[510] == 0x55 && b[511] == 0xaa) {
        for (int i=0; i<4; ++i) {
            const uint8_t *p=b+446+16*i;
            uint32_t start=sector_u32(p+8);
            if (!p[4] || !start || start >= card.csd.capacity) continue;
            if (p[4]==0xee) {
                if (sdmmc_read_sectors(&card,b,1,1)==ESP_OK && !memcmp(b,"EFI PART",8)) sig="GPT";
            } else if (sdmmc_read_sectors(&card,b,start,1)==ESP_OK) sig=boot_signature(b);
            break;
        }
    }
    if (sig) snprintf(detail,capacity,tr("%s detected; cannot mount"),sig);
}

static void detach(void)
{
    verify_media = false;
    if (fs) {
        f_mount(NULL, volume, 0);
        esp_vfs_fat_unregister_path(SD_CARD_ROOT);
        fs = NULL;
    }
    if (drive != FF_DRV_NOT_USED) {
        ff_diskio_unregister(drive);
        drive = FF_DRV_NOT_USED;
    }
    if (slot >= 0) {
#ifdef CONFIG_DAYLIGHT_EMODOT
        sdmmc_host_deinit_slot(slot);
        slot = -1;
#else
        sdspi_host_remove_device(slot);
        slot = -1;
        gpio_set_level(BSP_SD_SPI_CS, 1);
        gpio_set_direction(BSP_SD_SPI_CS, GPIO_MODE_OUTPUT);
#endif
    }
    detected_fault = false;
}

static esp_err_t mount_locked(void)
{
    sd_info_t old;
    sd_card_status(&old);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (old.state == SD_MOUNTED && media_present()) return ESP_OK;
#else
    int inserted = presence();
    if (inserted <= 0) {
        detach();
        slot_power(false);
        sd_state_t next = inserted == 0 ? SD_ABSENT : SD_UNKNOWN;
        publish(next, inserted == 0 ? N_("No card inserted") : N_("Card detect unavailable"), next != old.state);
        return ESP_ERR_NOT_FOUND;
    }
    if (old.state == SD_MOUNTED && !detected_fault) return ESP_OK;
#endif
    // On CoreS3, power-up and CMD0 must precede the first LCD transaction on new media.
    xSemaphoreTakeRecursive(bus_lock, portMAX_DELAY);
    detach();
    publish(SD_PRESENT, N_("Identifying card"), true);
    esp_err_t err = attach_card();
    if (err != ESP_OK) goto fail;
    verify_media = true;
    xSemaphoreGiveRecursive(bus_lock);
    err = ff_diskio_get_drive(&drive);
    if (err != ESP_OK) goto disk_fail;
    ff_diskio_register_sdmmc(drive, &card);
    volume[0] = '0' + drive;
    volume[1] = ':';
    esp_vfs_fat_conf_t conf = {.base_path=SD_CARD_ROOT, .fat_drive=volume, .max_files=8};
    err = esp_vfs_fat_register_cfg(&conf, &fs);
    if (err != ESP_OK) goto disk_fail;
    FRESULT fr = f_mount(fs, volume, 1);
    if (fr == FR_NO_FILESYSTEM) {
        char detail[64];
        diagnose_volume(detail,sizeof(detail));
        publish(SD_UNSUPPORTED, detail, false);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (fr != FR_OK) { err = ESP_FAIL; goto disk_fail; }
    const char *kind = fs->fs_type==FS_FAT12 ? N_("Mounted FAT12") : fs->fs_type==FS_FAT16 ? N_("Mounted FAT16") :
                       fs->fs_type==FS_FAT32 ? N_("Mounted FAT32") : fs->fs_type==FS_EXFAT ? N_("Mounted exFAT") : N_("Mounted card");
    publish(SD_MOUNTED, kind, false);
    return ESP_OK;
fail:
    xSemaphoreGiveRecursive(bus_lock);
disk_fail:
    detach();
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (err == ESP_ERR_NOT_FOUND) {
        publish(SD_ABSENT, N_("No card inserted"), true);
        return err;
    }
#else
    slot_power(false);
#endif
    char detail[64];
    snprintf(detail, sizeof(detail), tr("Card initialization: %s"), esp_err_to_name(err));
    publish(SD_FAULT, detail, true);
    return err;
}

esp_err_t sd_card_mount(void)
{
    if (!volume_lock || xSemaphoreTake(volume_lock, pdMS_TO_TICKS(2000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result = mount_locked();
    xSemaphoreGive(volume_lock);
#ifdef CONFIG_DAYLIGHT_EMODOT
    sd_card_detect_event();
#endif
    return result;
}

static bool current_card(uint32_t generation, bool mounted)
{
    sd_info_t s;
    sd_card_status(&s);
    if (generation != s.generation || (s.state != SD_MOUNTED && (mounted || s.state != SD_UNSUPPORTED)))
        return false;
    if (media_present()) return true;
    detected_fault = true;
    publish(SD_FAULT, N_("Card removed or changed"), true);
    return false;
}

bool sd_card_acquire(uint32_t generation, uint32_t timeout_ms)
{
    if (!volume_lock || xSemaphoreTake(volume_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return false;
    if (current_card(generation, true)) return true;
    xSemaphoreGive(volume_lock);
    return false;
}
void sd_card_release(void) { xSemaphoreGive(volume_lock); }

bool sd_card_cached_free_bytes(uint64_t *bytes)
{
    if (!bytes || !fs || !fs->fs_type || fs->n_fatent < 2 || !fs->csize || !card.csd.sector_size)
        return false;
    /* FatFs uses an out-of-range count when FSInfo has no usable count or
       the allocation table has yet to be scanned. Zero is a known full card. */
    if (fs->free_clst > fs->n_fatent - 2) return false;
    *bytes = (uint64_t)fs->free_clst * fs->csize * card.csd.sector_size;
    return true;
}

esp_err_t sd_card_eject(uint32_t generation)
{
    if (!volume_lock || xSemaphoreTake(volume_lock, 0) != pdTRUE) return ESP_ERR_INVALID_STATE;
    sd_info_t s;
    sd_card_status(&s);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s.generation == generation && (s.state == SD_MOUNTED || s.state == SD_UNSUPPORTED || s.state == SD_FAULT)) {
        detach();
#ifdef CONFIG_DAYLIGHT_EMODOT
        publish(SD_EJECTED, N_("Safe to remove"), true);
        err = ESP_OK;
#else
        bool off = slot_power(false);
        publish(off ? SD_EJECTED : SD_FAULT, off ? N_("Safe to remove") : N_("Card power control unavailable"), true);
        err = off ? ESP_OK : ESP_FAIL;
#endif
    }
    xSemaphoreGive(volume_lock);
    return err;
}

esp_err_t sd_card_format(uint32_t generation, uint32_t serial)
{
    (void)generation;
    (void)serial;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t set_rate(unsigned khz, int *actual)
{
    if (xSemaphoreTakeRecursive(bus_lock, pdMS_TO_TICKS(1500)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t err = card.host.set_card_clk(slot, khz);
    if (err == ESP_OK && actual) err = card.host.get_real_freq(slot, actual);
    xSemaphoreGiveRecursive(bus_lock);
    return err;
}

static esp_err_t timed_read(uint8_t *buffer, unsigned burst, uint32_t *crc, unsigned *elapsed)
{
    *crc = 0;
    int64_t start = esp_timer_get_time();
    /* Sample the same two areas at each speed. One burst holds the bus at a
       time, making a concurrent LCD scroll part of the qualification. */
    size_t starts[] = {0, card.csd.capacity / 2};
    esp_err_t err = ESP_OK;
    for (unsigned i = 0; i < sizeof(starts) / sizeof(*starts) && err == ESP_OK; ++i) {
        for (unsigned done = 0; done < RATE_SPAN && err == ESP_OK; done += burst) {
            err = sdmmc_read_sectors(&card, buffer, starts[i] + done, burst);
            if (err == ESP_OK) *crc = esp_rom_crc32_le(*crc, buffer, burst * RATE_SECTOR);
        }
    }
    *elapsed = (unsigned)(esp_timer_get_time() - start);
    return err;
}

esp_err_t sd_card_check_rate(uint32_t generation, char *message, size_t capacity)
{
    snprintf(message, capacity, "Card unavailable");
    if (!sd_card_acquire(generation, 1000)) return ESP_ERR_INVALID_STATE;
    if (card.csd.sector_size != RATE_SECTOR || card.csd.capacity < 2 * RATE_SPAN) {
        snprintf(message, capacity, "Unsupported card geometry");
        sd_card_release();
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *buffer = heap_caps_malloc(RATE_BURST * RATE_SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!buffer) {
        snprintf(message, capacity, "No DMA memory for card read samples");
        sd_card_release();
        return ESP_ERR_NO_MEM;
    }

    unsigned elapsed[4] = {0};
    int clock[4] = {0}, restored = 0;
    uint32_t baseline = 0;
    static const unsigned clocks[] = {SD_SAFE_KHZ, SD_SAFE_KHZ, 8000, 10000};
    esp_err_t err = ESP_OK;
    qualifying_rate = true;
    for (unsigned i = 0; i < sizeof(clocks) / sizeof(*clocks) && err == ESP_OK; ++i) {
        uint32_t crc;
        err = set_rate(clocks[i], &clock[i]);
        if (err != ESP_OK) break;
        err = timed_read(buffer, i ? RATE_BURST : 1, &crc, &elapsed[i]);
        if (!i) baseline = crc;
        else if (err == ESP_OK && crc != baseline) err = ESP_ERR_INVALID_CRC;
    }
    esp_err_t restore = set_rate(SD_SAFE_KHZ, &restored);
    qualifying_rate = false;
    if (restore != ESP_OK) {
        detected_fault = true;
        publish(SD_FAULT, N_("Card I/O failed or media changed"), true);
    } else if (!current_card(generation, true)) restore = ESP_ERR_INVALID_STATE;
    sd_card_release();
    free(buffer);
    if (restore != ESP_OK) err = restore;
    snprintf(message, capacity,
             "read-only bytes=%u single=%d/%u batch=%d/%u fast1=%d/%u fast2=%d/%u khz/us restored_khz=%d result=%s",
             2u * RATE_SPAN * RATE_SECTOR, clock[0], elapsed[0], clock[1], elapsed[1],
             clock[2], elapsed[2], clock[3], elapsed[3], restored, esp_err_to_name(err));
    return err;
}

esp_err_t sd_card_selftest(uint32_t generation)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    (void)generation;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!sd_card_acquire(generation, 1000)) return ESP_ERR_INVALID_STATE;
    char dir[28], path[44];
    int made = -1;
    for (int i = 0; i < 8; ++i) {
        snprintf(dir, sizeof(dir), SD_CARD_ROOT "/DL%06X", (unsigned)(esp_random() & 0xffffff));
        made = mkdir(dir, 0777);
        if (!made || errno != EEXIST) break;
    }
    bool ok = false;
    if (!made) {
        snprintf(path, sizeof(path), "%s/TEST.BIN", dir);
        int fd = open(path, O_WRONLY|O_CREAT|O_EXCL, 0600);
        if (fd >= 0) {
            uint32_t sample[8], check[8];
            for (size_t i = 0; i < 8; ++i) sample[i] = esp_random();
            ok = write(fd, sample, sizeof(sample)) == sizeof(sample) && fsync(fd) == 0;
            if (close(fd) != 0) ok = false;
            fd = open(path, O_RDONLY);
            if (fd < 0) ok = false;
            else {
                ok = ok && read(fd, check, sizeof(check)) == sizeof(check) && !memcmp(sample, check, sizeof(sample));
                if (close(fd) != 0) ok = false;
            }
            if (unlink(path) != 0) ok = false;
        }
        if (rmdir(dir) != 0) ok = false;
    }
    sd_card_release();
    return ok ? ESP_OK : ESP_FAIL;
#endif
}

static TaskHandle_t detect_task;

void sd_card_detect_event(void)
{
    if (detect_task) xTaskNotifyGive(detect_task);
}

static void monitor(void *arg)
{
    (void)arg;
#ifdef CONFIG_DAYLIGHT_EMODOT
    /* No mechanical detect signal. Check only an admitted card and only
       between leases. After insertion use SD Manager > Mount, avoiding
       repeated blind CMD0 resets, including after a deliberate eject. */
    for (;;) {
        sd_info_t s;
        sd_card_status(&s);
        bool idle = s.state != SD_MOUNTED && s.state != SD_UNSUPPORTED && s.state != SD_FAULT;
        ulTaskNotifyTake(pdTRUE, idle ? portMAX_DELAY : pdMS_TO_TICKS(2000));
        if (xSemaphoreTake(volume_lock, 0) != pdTRUE) continue;
        if (verify_media && !media_present()) {
            detach();
            publish(SD_ABSENT, N_("Card removed or changed"), true);
        }
        xSemaphoreGive(volume_lock);
    }
#else
    int prior = -2, stable = 0;
    for (;;) {
        /* Extra settling samples follow an edge. A slow poll also covers a
           missed interrupt, expander errors and board variants. */
        unsigned wait_ms = !io_wake_active() ? 250 : stable < 2 ? 100 : 1000;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
        int now = presence();
        if (now != prior) { prior=now; stable=0; continue; }
        if (stable < 2) ++stable;
        if (stable < 2 || xSemaphoreTake(volume_lock, 0) != pdTRUE) continue;
        sd_info_t s;
        sd_card_status(&s);
        if (now <= 0) {
            sd_state_t next = now == 0 ? SD_ABSENT : SD_UNKNOWN;
            if (s.state != next) {
                detach();
                slot_power(false);
                publish(next, now == 0 ? N_("No card inserted") : N_("Card detect unavailable"), true);
            }
        } else if (s.state == SD_ABSENT || s.state == SD_UNKNOWN || detected_fault) {
            mount_locked();
        }
        xSemaphoreGive(volume_lock);
    }
#endif
}

void sd_card_monitor_start(void)
{
    if (xTaskCreate(monitor, "card-detect", 4608, NULL, 3, &detect_task) != pdPASS)
        ESP_LOGE("sd", "Detection task unavailable; use explicit mount");
}

#ifndef CONFIG_DAYLIGHT_EMODOT
/* A frame of several strips keeps the bus from its first strip to its last.
   A strip that is not the last is handed to the DMA and the call returns, so
   the next strip is drawn while this one goes to the panel; the next command
   waits for it. more() says whether another strip of the same frame follows.
   The card waits for the frame, about one refresh. */
static bool (*lcd_more)(void);
static TaskHandle_t frame_owner;
void sd_card_lcd_pipeline(bool (*more)(void)) { lcd_more = more; }

static esp_err_t lcd_write(esp_lcd_panel_io_t *io, int command, const void *data, size_t n, bool pixels)
{
    (void)io;
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    bool open = frame_owner == self;
    if (!open) xSemaphoreTakeRecursive(bus_lock, portMAX_DELAY);
    // The SPI input matrix stays connected to GPIO35 even while the LCD uses
    // the pad as a D/C output. Pin direction is only changed with both CS high.
    esp_err_t err = open ? ESP_OK : gpio_set_direction(BSP_LCD_DC, GPIO_MODE_INPUT_OUTPUT);
    bool keep = open;
    if (err == ESP_OK && pixels) {
        err = esp_lcd_panel_io_tx_color(raw_lcd, command, data, n);
        keep = err == ESP_OK && lcd_more && lcd_more();
        if (!keep) {
            // IDF drains all queued DMA descriptors before its (empty) polling call.
            esp_err_t drained = esp_lcd_panel_io_tx_param(raw_lcd, -1, NULL, 0);
            if (err == ESP_OK) err = drained;
        }
    } else if (err == ESP_OK) err = esp_lcd_panel_io_tx_param(raw_lcd, command, data, n);
    if (keep) {
        frame_owner = self;
        return err;
    }
    frame_owner = NULL;
    gpio_set_direction(BSP_LCD_DC, GPIO_MODE_INPUT);
    xSemaphoreGiveRecursive(bus_lock);
    return err;
}
static esp_err_t lcd_param(esp_lcd_panel_io_t *io,int c,const void *data,size_t n) { return lcd_write(io,c,data,n,false); }
static esp_err_t lcd_color(esp_lcd_panel_io_t *io,int c,const void *data,size_t n) { return lcd_write(io,c,data,n,true); }
static esp_err_t lcd_callbacks(esp_lcd_panel_io_t *io, const esp_lcd_panel_io_callbacks_t *cb, void *ctx)
{
    (void)io;
    return esp_lcd_panel_io_register_event_callbacks(raw_lcd, cb, ctx);
}

esp_err_t sd_card_lcd_io(esp_lcd_panel_io_handle_t *out)
{
    const esp_lcd_panel_io_spi_config_t cfg = {.dc_gpio_num=BSP_LCD_DC, .cs_gpio_num=BSP_LCD_CS, .pclk_hz=BSP_LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits=8, .lcd_param_bits=8, .spi_mode=0, .trans_queue_depth=2};
    esp_err_t err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BSP_LCD_SPI_NUM, &cfg, &raw_lcd);
    if (err != ESP_OK) return err;
    esp_rom_gpio_connect_in_signal(BSP_LCD_DC, spi_periph_signal[BSP_LCD_SPI_NUM].spiq_in, false);
    gpio_set_direction(BSP_LCD_DC, GPIO_MODE_INPUT);
    lcd_io = (esp_lcd_panel_io_t){.tx_param=lcd_param, .tx_color=lcd_color, .register_event_callbacks=lcd_callbacks};
    *out = &lcd_io;
    return ESP_OK;
}
#endif

esp_err_t sd_card_bus_init(void)
{
    bus_lock = xSemaphoreCreateRecursiveMutex();
    volume_lock = xSemaphoreCreateMutex();
    if (!bus_lock || !volume_lock) return ESP_ERR_NO_MEM;
#ifdef CONFIG_DAYLIGHT_EMODOT
    /* No GPIO changes, probes or volume access before SD Manager > Mount. */
    publish(SD_UNKNOWN, N_("Mount an SD card"), false);
#else
    i2c_master_bus_handle_t i2c;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &i2c) != ESP_OK) return ESP_FAIL;
    i2c_device_config_t dev = {.device_address=0x34, .dev_addr_length=I2C_ADDR_BIT_LEN_7, .scl_speed_hz=400000};
    if (i2c_master_bus_add_device(i2c, &dev, &pmic) != ESP_OK) return ESP_FAIL;
    dev.device_address = 0x58;
    if (i2c_master_bus_add_device(i2c, &dev, &expander) != ESP_OK) return ESP_FAIL;
    board_pin_lock();
    bool input = reg_update(expander, 0x12, 0x10, 0x10) && reg_update(expander, 0x04, 0x10, 0x10);
    board_pin_unlock();
    if (input) io_wake_bind(expander);
    const spi_bus_config_t bus = {.sclk_io_num=BSP_LCD_PCLK, .mosi_io_num=BSP_LCD_MOSI,
        .miso_io_num=BSP_LCD_DC, .quadwp_io_num=-1, .quadhd_io_num=-1, .max_transfer_sz=320*48*2};
    esp_err_t err = spi_bus_initialize(BSP_LCD_SPI_NUM, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) return err;
    if (input && sdspi_host_init() == ESP_OK) {
        if (crashlog_safe_start()) {
            /* A start after three failed ones leaves the card alone, as if it
               had been ejected: Files can mount it when asked. */
            slot_power(false);
            publish(SD_EJECTED, N_("Left alone by the safe start"), true);
        } else (void)sd_card_mount(); // Read-only admission: never format on boot or insertion.
    } else {
        slot_power(false);
        publish(SD_UNKNOWN, N_("Card driver unavailable"), true);
    }
#endif
    return ESP_OK;
}
