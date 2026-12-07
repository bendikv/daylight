#include "board.h"
#include "esp_rom_sys.h"
#include "soc/io_mux_reg.h"
#include "soc/gpio_periph.h"
#include "soc/gpio_reg.h"
#include "crashlog.h"
#include "esp_timer.h"
#include <time.h>
#include "sd_card.h"
#include "esp_lcd_ili9341.h"
#include "driver/gpio.h"
#include "freertos/semphr.h"
#include "core_touch.h"

#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"

static i2c_master_dev_handle_t rtc;
static i2c_master_dev_handle_t pmic;
static SemaphoreHandle_t pin_mutex;
void board_pin_lock(void) { xSemaphoreTake(pin_mutex, portMAX_DELAY); }
void board_pin_unlock(void) { xSemaphoreGive(pin_mutex); }
static bool power_key_ready;

enum {
    AXP_COMMON_CONFIG = 0x10,
    AXP_IRQ_ENABLE_1 = 0x41,
    AXP_IRQ_STATUS_1 = 0x49,
    AXP_KEY_SHORT = 1u << 3,
    AXP_SOFT_OFF = 1u << 0,
    AXP_SOFT_RESET = 1u << 1,
};

static i2c_master_dev_handle_t i2c_device(i2c_master_bus_handle_t bus, unsigned address)
{
    i2c_master_dev_handle_t device = NULL;
    i2c_device_config_t config = {
        .device_address = address,
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(bus, &config, &device) != ESP_OK) return NULL;
    return device;
}

static bool read_regs(i2c_master_dev_handle_t device, uint8_t address, uint8_t *data, size_t length)
{
    return device && i2c_master_transmit_receive(device, &address, 1, data, length, 60) == ESP_OK;
}

static bool write_reg(i2c_master_dev_handle_t device, uint8_t address, uint8_t value)
{
    uint8_t buffer[] = {address, value};
    return device && i2c_master_transmit(device, buffer, sizeof(buffer), 60) == ESP_OK;
}

static int panel_id;
int board_panel_id(void) { return panel_id; }

static int detect_panel(esp_lcd_touch_handle_t touch)
{
    uint8_t id = 0;
    uint8_t normal_mode = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (esp_lcd_panel_io_tx_param(touch->io, 0x00, &normal_mode, 1) == ESP_OK &&
            esp_lcd_panel_io_rx_param(touch->io, 0xa6, &id, 1) == ESP_OK &&
            (id == 0x10 || id == 0x12)) break;
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    return id;
}

// ILI9342E-specific tail of Espressif's display initialization table.
// Copyright 2026 Espressif Systems (Shanghai) CO LTD. Apache-2.0.
// esp-bsp/bsp/m5stack_core_s3/priv_include/ili9342e_init_cmds.h (658b037).
// The preceding common ILI9341 commands are issued by bsp_display_new().
static esp_err_t init_e_panel(esp_lcd_panel_io_handle_t io)
{
    static const struct { uint8_t cmd, count, data[15]; } extra[] = {
        {0xdd,1,{1}}, {0x3a,1,{0x55}}, {0x21,0,{0}}, {0x36,1,{8}},
        {0xd5,1,{0}}, {0xb1,1,{0x22}}, {0xc8,1,{0x38}}, {0xcb,1,{0x1c}},
        {0xc9,1,{0x1a}}, {0xca,1,{0x1a}}, {0xb7,4,{0x5a,0x41,0x11,0x19}},
        {0xe4,15,{0x04,0x08,0x11,0x06,0x12,0x07,0x3a,0x76,0x47,0x07,0x0f,0x0a,0x11,0x19,0x05}},
        {0xe5,15,{0x02,0x03,0x07,0x06,0x12,0x07,0x36,0x5f,0x48,0x06,0x10,0x0c,0x16,0x14,0x09}},
        {0x11,0,{0}}, {0x29,0,{0}},
    };
    for (size_t i = 0; i < sizeof(extra)/sizeof(extra[0]); ++i) {
        esp_err_t error = esp_lcd_panel_io_tx_param(io, extra[i].cmd, extra[i].data, extra[i].count);
        if (error != ESP_OK) return error;
        if (extra[i].cmd == 0x11 || extra[i].cmd == 0x29) vTaskDelay(pdMS_TO_TICKS(120));
    }
    return ESP_OK;
}

enum { STRIP_LINES = 48 };
static uint32_t milliseconds(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static esp_lcd_panel_handle_t lcd_panel;
/* Asked while a strip is being sent: does the same frame have another? */
static bool more_strips(void)
{
    lv_display_t *display = lv_display_get_default();
    return display && !lv_display_flush_is_last(display);
}

esp_err_t board_init(void)
{
    const char *tag = "board";
    lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
    cfg.task_affinity = 1;
    /* LVGL reads the time itself (below). The port's own tick, a timer every
       5 ms, would wake the processor 200 times a second and never let it
       sleep, so it is set to once an hour. */
    cfg.timer_period_ms = 3600000;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&cfg), tag, "LVGL task");
    if (!board_display_lock(0)) return ESP_ERR_TIMEOUT;
    lv_tick_set_cb(milliseconds);
    board_display_unlock();
    pin_mutex = xSemaphoreCreateMutex();
    if (!pin_mutex) return ESP_ERR_NO_MEM;
    // Set both chip-select output latches high before switching on socket power.
    gpio_set_level(BSP_LCD_CS, 1);
    gpio_set_level(BSP_SD_SPI_CS, 1);
    gpio_set_direction(BSP_LCD_CS, GPIO_MODE_OUTPUT);
    gpio_set_direction(BSP_SD_SPI_CS, GPIO_MODE_OUTPUT);
    ESP_RETURN_ON_ERROR(bsp_display_brightness_init(), tag, "Display power");
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_master_get_bus_handle(BSP_I2C_NUM, &bus), tag, "Board I2C");
    rtc = i2c_device(bus, 0x51);
    pmic = i2c_device(bus, 0x34);
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_touch_handle_t touch = NULL;
    ESP_RETURN_ON_ERROR(bsp_touch_new(NULL, &touch), tag, "Touch setup");
    if (!touch) return ESP_ERR_NOT_FOUND;
    // BSP touch setup initializes the expander and its P0 push-pull mode.
    // Release LCD reset and preserve every other P1 level.
    i2c_master_dev_handle_t expander = i2c_device(bus, 0x58);
    uint8_t p1;
    bool lcd_reset = read_regs(expander, 0x03, &p1, 1) && write_reg(expander, 0x03, p1 | 3);
    if (expander) i2c_master_bus_rm_device(expander);
    if (!lcd_reset) return ESP_FAIL;
    ESP_RETURN_ON_ERROR(sd_card_bus_init(), tag, "Shared LCD/SD SPI bus");
    ESP_RETURN_ON_ERROR(sd_card_lcd_io(&io), tag, "LCD transport");
    const esp_lcd_panel_dev_config_t lcd = {
        .reset_gpio_num=BSP_LCD_RST, .rgb_ele_order=BSP_LCD_COLOR_SPACE, .bits_per_pixel=BSP_LCD_BITS_PER_PIXEL,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(io, &lcd, &panel), tag, "LCD setup");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), tag, "LCD reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), tag, "LCD initialization");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(panel, true), tag, "LCD color");
    panel_id = detect_panel(touch);
    if (panel_id == 0x12) ESP_RETURN_ON_ERROR(init_e_panel(io), tag, "ILI9342E setup");
    ESP_LOGI(tag, "Touch firmware 0x%02x, LCD %s", panel_id,
             panel_id == 0x12 ? "ILI9342E" : panel_id == 0x10 ? "ILI9342C" : "unidentified (default sequence)");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel, true), tag, "LCD enable");
    lcd_panel = panel;
    const lvgl_port_display_cfg_t display_cfg = {
        .panel_handle = panel, .io_handle = io, .hres = BSP_LCD_H_RES, .vres = BSP_LCD_V_RES,
        /* Two strips of STRIP_LINES lines: one goes to the panel while the
           next is drawn into the other. */
        .buffer_size = BSP_LCD_H_RES * STRIP_LINES, .double_buffer = true,
        .flags = {.buff_dma = true, .swap_bytes = BSP_LCD_BIGENDIAN},
    };
    lv_display_t *display = lvgl_port_add_disp(&display_cfg);
    if (!display) return ESP_ERR_NO_MEM;
    sd_card_lcd_pipeline(more_strips);
    if (!board_display_lock(0)) return ESP_ERR_TIMEOUT;
    lv_indev_t *pointer = daylight_add_touch(display, touch);
    board_display_unlock();
    if (!pointer) return ESP_FAIL;
    /* In light sleep the SDK lets every pin go, which is right for unused
       inputs. These keep what they drive: both chip selects stay high, the
       panel and the audio parts see steady lines, and the I2C bus stays released. */
    static const gpio_num_t steady[] = {
        BSP_LCD_CS, BSP_SD_SPI_CS, BSP_LCD_PCLK, BSP_LCD_MOSI, BSP_LCD_DC, BSP_I2C_SCL, BSP_I2C_SDA,
        BSP_I2S_SCLK, BSP_I2S_MCLK, BSP_I2S_LCLK, BSP_I2S_DOUT, BSP_I2S_DSIN,
    };
    for (unsigned i = 0; i < sizeof(steady) / sizeof(steady[0]); ++i) gpio_sleep_sel_dis(steady[i]);
    /* A start after three failed ones leaves the card alone. */
    if (!crashlog_safe_start()) sd_card_monitor_start();
    return ESP_OK;
}

void board_display_power(bool on)
{
    if (!lcd_panel) return;
    if (on) {
        esp_lcd_panel_disp_sleep(lcd_panel, false);
        esp_lcd_panel_disp_on_off(lcd_panel, true);
    } else {
        esp_lcd_panel_disp_on_off(lcd_panel, false);
        esp_lcd_panel_disp_sleep(lcd_panel, true);
    }
}

bool board_display_lock(uint32_t timeout_ms) { return bsp_display_lock(timeout_ms); }
void board_display_unlock(void) { bsp_display_unlock(); }

void board_set_brightness(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    board_pin_lock();
    uint8_t rails;
    if (!read_regs(pmic, 0x90, &rails, 1)) {
        board_pin_unlock();
        return;
    }
    // DLDO1 (backlight) is bit 7. Preserve all other rails, including the audio PA.
    uint8_t next = percent ? (rails | 0x80) : (rails & 0x7f);
    if (percent) write_reg(pmic, 0x99, 20 + (8 * percent) / 100);
    if (rails != next) write_reg(pmic, 0x90, next);
    board_pin_unlock();
}

static int pmic_read(uint8_t reg)
{
    uint8_t byte;
    return read_regs(pmic, reg, &byte, 1) ? byte : -1;
}

bool board_power_key_init(void)
{
    if (power_key_ready) return true;
    int enabled = pmic_read(AXP_IRQ_ENABLE_1);
    if (enabled < 0) return false;
    // Retire a boot-time event. W1C applies to each bit individually.
    if (!write_reg(pmic, AXP_IRQ_STATUS_1, AXP_KEY_SHORT)) return false;
    if (!(enabled & AXP_KEY_SHORT) &&
        !write_reg(pmic, AXP_IRQ_ENABLE_1, enabled | AXP_KEY_SHORT)) return false;
    power_key_ready = true;
    return true;
}

bool board_take_power_click(void)
{
    if (!power_key_ready) return false;
    // The PMIC classifies a short press separately from raw edges and long holds.
    // A completed click stays latched across polls until this acknowledgement.
    int status = pmic_read(AXP_IRQ_STATUS_1);
    if (status < 0 || !(status & AXP_KEY_SHORT)) return false;
    return write_reg(pmic, AXP_IRQ_STATUS_1, AXP_KEY_SHORT);
}

bool board_power_off(void)
{
    int control = pmic_read(AXP_COMMON_CONFIG);
    if (control < 0 || (control & AXP_SOFT_RESET)) return false;
    return write_reg(pmic, AXP_COMMON_CONFIG, control | AXP_SOFT_OFF);
}

int board_pmic_register(uint8_t address)
{
    return pmic_read(address);
}

void board_pin0_probe(char *out, size_t capacity)
{
    PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[GPIO_NUM_0]); /* reading it changes nothing it drives */
    unsigned low = 0, edges = 0;
    int last = gpio_get_level(GPIO_NUM_0);
    for (int i = 0; i < 10000; ++i) { /* 50 ms */
        int level = gpio_get_level(GPIO_NUM_0);
        low += !level;
        edges += level != last;
        last = level;
        esp_rom_delay_us(5);
    }
    snprintf(out, capacity, "driven=%u low=%u/10000 edges=%u", (unsigned)(REG_READ(GPIO_ENABLE_REG) & 1), low, edges);
}

power_state_t board_get_power(void)
{
    // One burst preserves the relationship between current direction and input state.
    uint8_t status[2] = {0};
    bool valid = read_regs(pmic, 0x00, status, sizeof(status));
    int detector = valid ? pmic_read(0x68) : -1;
    int modules = valid ? pmic_read(0x18) : -1;
    int gauge = valid ? pmic_read(0xa4) : -1;
    return power_decode(valid ? status[0] : -1, valid ? status[1] : -1,
                        gauge, modules, detector, usb_serial_jtag_is_connected());
}

static int from_bcd(uint8_t b)
{
    if ((b & 15) > 9 || (b >> 4) > 9) return -1;
    return (b >> 4) * 10 + (b & 15);
}

static uint8_t to_bcd(int value) { return ((value / 10) << 4) | (value % 10); }

// BM8563 auto-increment reads latch the clock/calendar during the transaction.
static bool read_hms(const uint8_t regs[9], int *hour, int *minute, int *second)
{
    if ((regs[0] & 0x20) || (regs[2] & 0x80)) return false; // STOP or voltage-low flag.
    *second = from_bcd(regs[2] & 0x7f);
    *minute = from_bcd(regs[3] & 0x7f);
    *hour = from_bcd(regs[4] & 0x3f);
    return *second >= 0 && *second < 60 && *minute >= 0 && *minute < 60 && *hour >= 0 && *hour < 24;
}

static int calendar_days(const uint8_t regs[9])
{
    static const int days_in_month[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int year = from_bcd(regs[8]);
    int month = from_bcd(regs[7] & 0x1f);
    int day = from_bcd(regs[5] & 0x3f);
    if (year < 0 || month < 1 || month > 12 || day < 1) return -1;
    bool leap = year % 4 == 0;  // Board's contemporary 2000–2099 calendar.
    if (day > days_in_month[month - 1] + (month == 2 && leap)) return -1;
    int days = year * 365 + (year + 3) / 4 + day - 1;
    for (int i = 1; i < month; ++i) days += days_in_month[i - 1] + (i == 2 && leap);
    return days;
}

bool board_get_clock(int *hour, int *minute, int *second)
{
    uint8_t regs[9];
    return read_regs(rtc, 0, regs, sizeof(regs)) && read_hms(regs, hour, minute, second);
}

bool board_rtc_epoch(int64_t *seconds)
{
    uint8_t regs[9];
    int hour, minute, second;
    if (!read_regs(rtc, 0, regs, sizeof(regs)) || !read_hms(regs, &hour, &minute, &second)) return false;
    int days = calendar_days(regs);
    if (days < 0) return false;
    *seconds = 946684800LL + (int64_t)days * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

bool board_set_clock(int hour, int minute)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    uint8_t regs[9];
    if (!read_regs(rtc, 0, regs, sizeof(regs))) return false;
    // Only seed the date if the existing calendar has no valid day. 2000-01-01 is Saturday.
    uint8_t time_and_date[] = {0x02, 0, to_bcd(minute), to_bcd(hour), 0x01, 6, 0x01, 0x00};
    size_t count = calendar_days(regs) < 0 ? sizeof(time_and_date) : 4;
    if (i2c_master_transmit(rtc, time_and_date, count, 60) != ESP_OK) return false;
    return !(regs[0] & 0x20) || write_reg(rtc, 0, regs[0] & ~0x20);
}

unsigned board_detect_peripherals(void)
{
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK) return 0;
    unsigned detected = 0;
    if (i2c_master_probe(bus, 0x69, 40) == ESP_OK) {
        i2c_master_dev_handle_t imu = i2c_device(bus, 0x69);
        uint8_t chip;
        if (read_regs(imu, 0x00, &chip, 1) && chip == 0x24) detected |= BOARD_HAS_BMI270;
        if (imu) i2c_master_bus_rm_device(imu);
    }
    if (i2c_master_probe(bus, 0x23, 40) == ESP_OK) {
        i2c_master_dev_handle_t light = i2c_device(bus, 0x23);
        uint8_t id[2];
        if (read_regs(light, 0x86, id, sizeof(id)) && (id[0] >> 4) == 9 && id[1] == 0x05)
            detected |= BOARD_HAS_LTR553;
        if (light) i2c_master_bus_rm_device(light);
    }
    return detected;
}


bool board_set_rtc_epoch(int64_t local_epoch)
{
    time_t value = (time_t)local_epoch;
    struct tm date;
    if ((int64_t)value != local_epoch || !gmtime_r(&value, &date) ||
        date.tm_year < 100 || date.tm_year > 199) return false;
    uint8_t control;
    if (!read_regs(rtc, 0, &control, 1)) return false;
    uint8_t data[] = {0x02, to_bcd(date.tm_sec), to_bcd(date.tm_min), to_bcd(date.tm_hour),
                      to_bcd(date.tm_mday), (uint8_t)date.tm_wday, to_bcd(date.tm_mon + 1),
                      to_bcd(date.tm_year - 100)};
    if (i2c_master_transmit(rtc, data, sizeof(data), 60) != ESP_OK) return false;
    return !(control & 0x20) || write_reg(rtc, 0, control & ~0x20);
}
