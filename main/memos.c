#include "memos.h"
#include "lang.h"
#include "memo_archive.h"
#include "memo_alarm.h"
#include "memo_capture.h"
#if DAYLIGHT_STAGE >= 4
#include "voice_shortcut.h"
#include "fidget_sound.h"
#endif
#include "esp_heap_caps.h"
#include "settings.h"
#include "board.h"
#include "paw_steps.h"
#include "sd_card.h"

#include <stdatomic.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sdkconfig.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "emodot.h"
// VIEWESMART ESP32S3-EMO-Dot / emo-dot-1.8/config.h. Standard EchoEar
// audio pins would drive this board's display, touch and SD card lines.
#define BSP_I2S_MCLK GPIO_NUM_11
#define BSP_I2S_SCLK GPIO_NUM_14
#define BSP_I2S_LCLK GPIO_NUM_13
#define BSP_I2S_DOUT GPIO_NUM_12
#define BSP_I2S_DSIN GPIO_NUM_38
#else
#include "bsp/esp-bsp.h"
#endif
#include "esp_codec_dev_defaults.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_rom_gpio.h"
#include "soc/i2s_periph.h"
#include "driver/i2c_master.h"
#include "driver/pulse_cnt.h"
#include "esp_rom_sys.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#define INTERNAL_MOUNT "/notes"
#define RESERVED_BYTES (32 * 1024u)

#define NOTE_DIR INTERNAL_MOUNT "/DAYLIGHT"
#define PENDING_PATH NOTE_DIR "/PENDING.TMP"
#define CARD_NOTE_DIR SD_CARD_ROOT "/DAYMEMOS"
#define RATE ((unsigned)MEMO_RATE)

enum { SCAN = 1, RECORD = 2, PLAY = 4, CHIME = 8, BROWSE = 16, DELETE_NOTE = 32, AUDIO_TEST = 64, FLUSH = 128, STREAM = 256, LATEST = 512, SHORT = 1024, PROMPT = 2048 };
static TaskHandle_t worker;
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static enum { OPEN, DRAINING, DRAINED, FLUSH_FAILED } shutdown_state;
static unsigned pending_commands, shutdown_generation;
static bool storage_write_failed; // Worker-owned until the next shutdown attempt.
static int output_gain = 32768;
static size_t (*stream_block)(int16_t *, size_t);
static void (*stream_ended)(bool);
#if DAYLIGHT_STAGE >= 4
static memos_prompt_block_t prompt_block;
static memos_prompt_end_t prompt_done;
static bool prompt_released, prompt_ready;
static int64_t prompt_deadline;
/* Bit zero marks the visible alarm. The other bits identify its epoch, so a
   proposal earned before an alarm cannot be accepted after dismissal. */
static uint32_t prompt_context;
#endif
static memo_state_t state = MEMO_IDLE;
static char message[64] = "Checking storage";
static char visible_detail[96] = N_("Checking storage");
static bool has_note, stop_requested, internal_ready, short_audio_busy;
static memo_alarm_t daily_alarm;
static int daily_alarm_volume;
static int64_t daily_alarm_deadline;
static bool selected_sd, shown_sd, storage_working;
static uint32_t selection_generation, action_generation;
static uint32_t catalog_generation;
static memo_meter_t visible_meter;
static int browse_steps;
static int selected, visible_selection, delete_target;
static int selected_rank, note_count;
static int visible_rank, visible_count;
static const audio_codec_if_t *speaker, *mic;
static i2s_chan_handle_t tx_chan, rx_chan;
static bool tx_running, mic_running, speaker_running;
// The only user of the buffer and the codecs is the worker.
enum { BLOCK = 441 }; // 20 ms at 22.05 kHz.
// CoreS3 speaker reference uses 48 kHz. Stored WAVs keep their original rate.
enum { BUS_RATE = 48000, BUS_BLOCK = BUS_RATE / 50 };
/* The 9.4 KB of sample buffers live in PSRAM, not in the internal RAM the
   radios need: one block, taken once in memos_init(). */
typedef struct {
    int16_t samples[BLOCK], right_mic[BLOCK];
    int16_t stereo_out[2 * BUS_BLOCK], stereo_in[2 * BUS_BLOCK];
} audio_buffers_t;
static audio_buffers_t *audio_buffers;
#define samples (audio_buffers->samples)
#define right_mic (audio_buffers->right_mic)
#define stereo_out (audio_buffers->stereo_out)
#define stereo_in (audio_buffers->stereo_in)
#ifndef CONFIG_DAYLIGHT_EMODOT
static int pll_status, class_d_status, pll_source;
#endif
static bool amp_ready;

/* text is English and goes to the status the USB port reports; shown is what
   the Notes page says, in the language of the screen (NULL: text, translated). */
static void publish_shown(const char *text, const char *shown, bool available)
{
    char next[sizeof(message)] = {0};
    const char *storage = shown_sd ? "SD" : "Internal";
    if (available && note_count)
        snprintf(next, sizeof(next), "%s %d/%d  /  %s", storage, selected_rank, note_count, text);
    else snprintf(next, sizeof(next), "%s  /  %s", storage, text);
    char detail[sizeof(visible_detail)] = {0};
    snprintf(detail, sizeof(detail), "%s", shown ? shown : tr(text));
    portENTER_CRITICAL(&guard);
    memcpy(visible_detail, detail, sizeof(visible_detail));
    memcpy(message, next, sizeof(message));
    has_note = available;
    visible_selection = available ? selected : 0;
    visible_rank = available ? selected_rank : 0;
    visible_count = available ? note_count : 0;
    selection_generation = catalog_generation;
    portEXIT_CRITICAL(&guard);
}

static void publish(const char *text, bool available) { publish_shown(text, NULL, available); }

static bool stopped(void)
{
    portENTER_CRITICAL(&guard);
    bool stop = stop_requested;
    portEXIT_CRITICAL(&guard);
    return stop;
}

void memos_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    int gain = (percent * percent * 32768 + 5000) / 10000;
    portENTER_CRITICAL(&guard);
    output_gain = gain;
    portEXIT_CRITICAL(&guard);
}

void memos_cancel_shutdown(void)
{
    portENTER_CRITICAL(&guard);
    shutdown_state = OPEN;
    ++shutdown_generation;
    pending_commands &= ~FLUSH;
    portEXIT_CRITICAL(&guard);
}

bool memos_prepare_shutdown(void)
{
    portENTER_CRITICAL(&guard);
    if (shutdown_state == OPEN) {
        ++shutdown_generation;
        if (worker) {
            shutdown_state = DRAINING;
            memo_alarm_cancel(&daily_alarm);
            if (state != MEMO_IDLE) stop_requested = true;
            pending_commands |= FLUSH;
        } else shutdown_state = DRAINED;
    }
    unsigned generation = shutdown_generation;
    portEXIT_CRITICAL(&guard);
    if (worker) xTaskNotify(worker, 1, eSetBits);
    int64_t deadline = esp_timer_get_time() + 8000000;
    for (;;) {
        bool timeout = esp_timer_get_time() >= deadline;
        portENTER_CRITICAL(&guard);
        bool same = generation == shutdown_generation;
        bool ready = same && shutdown_state == DRAINED;
        bool done = !same || ready || shutdown_state == FLUSH_FAILED || timeout;
        if (same && done && !ready) {
            shutdown_state = OPEN;
            ++shutdown_generation;
            pending_commands &= ~FLUSH;
        }
        portEXIT_CRITICAL(&guard);
        if (done) return ready;
        vTaskDelay(1);
    }
}

static void request_audio(unsigned cmd, memo_state_t next)
{
    if (!worker) return;
    sd_info_t card;
    sd_card_status(&card);
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !short_audio_busy &&
                    !memo_alarm_busy(&daily_alarm) && (!selected_sd || (card.state == SD_MOUNTED &&
                     (cmd != PLAY || selection_generation == card.generation)));
    if (accepted) {
        pending_commands |= cmd;
        state = next;
        stop_requested = false;
        if (cmd == RECORD) daily_alarm.stopped_recording = false;
        action_generation = card.generation;
        visible_meter = (memo_meter_t){0};
        visible_detail[0] = 0;
        strcpy(message, N_("Opening storage"));
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, cmd, eSetBits);
}

void memos_record(void) { request_audio(RECORD, MEMO_RECORDING); }
void memos_play(void) { request_audio(PLAY, MEMO_PLAYING); }

void memos_toggle_storage(void)
{
    if (!worker) return;
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !storage_working;
    if (accepted) {
        selected_sd = !selected_sd;
        pending_commands = (pending_commands & ~BROWSE) | SCAN;
        browse_steps = 0;
        visible_selection = visible_rank = visible_count = 0;
        has_note = false;
        visible_detail[0] = 0;
        strcpy(message, N_("Opening storage"));
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, SCAN, eSetBits);
}
bool memos_stream_start(size_t (*block)(int16_t *, size_t), void (*ended)(bool))
{
    if (!worker || !block || !ended) return false;
    portENTER_CRITICAL(&guard);
    bool ok = shutdown_state == OPEN && state == MEMO_IDLE && !short_audio_busy && !delete_target &&
              !memo_alarm_busy(&daily_alarm);
    if (ok) {
        stream_block = block;
        stream_ended = ended;
        state = MEMO_PLAYING;
        pending_commands |= STREAM;
        stop_requested = false;
    }
    portEXIT_CRITICAL(&guard);
    if (ok) xTaskNotify(worker, STREAM, eSetBits);
    return ok;
}
void memos_stream_stop(void)
{
    portENTER_CRITICAL(&guard);
    if (stream_block) stop_requested = true;
    portEXIT_CRITICAL(&guard);
}
#if DAYLIGHT_STAGE >= 4
bool memos_prompt_start(memos_prompt_block_t block, memos_prompt_end_t done)
{
    if (!worker || !block || !done) return false;
    int64_t deadline = esp_timer_get_time() + VOICE_SHORTCUT_FRAMES * 20000;
    portENTER_CRITICAL(&guard);
    bool ok = shutdown_state == OPEN && state == MEMO_IDLE && !short_audio_busy && !delete_target &&
              !(prompt_context & MEMOS_PROMPT_ALARM_ACTIVE) && !memo_alarm_busy(&daily_alarm) &&
              !storage_working && !(pending_commands & (SCAN | BROWSE | LATEST));
    if (ok) {
        prompt_block = block;
        prompt_done = done;
        prompt_released = prompt_ready = false;
        stop_requested = false;
        prompt_deadline = deadline;
        visible_meter = (memo_meter_t){0};
        state = MEMO_RECORDING;
        pending_commands |= PROMPT;
    }
    portEXIT_CRITICAL(&guard);
    if (ok) xTaskNotify(worker, PROMPT, eSetBits);
    return ok;
}
uint32_t memos_prompt_context(void)
{
    portENTER_CRITICAL(&guard);
    uint32_t context = prompt_context;
    portEXIT_CRITICAL(&guard);
    return context;
}

bool memos_prompt_listening(void)
{
    portENTER_CRITICAL(&guard);
    bool ready = prompt_ready && !prompt_released && !stop_requested;
    portEXIT_CRITICAL(&guard);
    return ready;
}

void memos_prompt_stop(bool discard)
{
    portENTER_CRITICAL(&guard);
    if (prompt_block) {
        prompt_released = true;
        if (discard) stop_requested = true;
    }
    portEXIT_CRITICAL(&guard);
}
#endif

void memos_rescan(void)
{
    if (!worker) return;
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN;
    if (accepted) pending_commands |= SCAN;
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, SCAN, eSetBits);
}

void memos_select(int direction)
{
    if (!worker || !direction) return;
    portENTER_CRITICAL(&guard);
    bool idle = shutdown_state == OPEN && state == MEMO_IDLE;
    if (idle) {
        pending_commands |= BROWSE;
        if (browse_steps < 32 && browse_steps > -32) browse_steps += direction > 0 ? 1 : -1;
    }
    portEXIT_CRITICAL(&guard);
    if (idle) xTaskNotify(worker, BROWSE, eSetBits);
}

void memos_latest(void)
{
    if (!worker) return;
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target;
    if (accepted) { pending_commands |= LATEST; browse_steps = 0; }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, LATEST, eSetBits);
}

void memos_delete_selected(void)
{
    if (!worker) return;
    sd_info_t card;
    sd_card_status(&card);
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && visible_selection != 0 &&
                    !delete_target && !short_audio_busy && (!selected_sd || (card.state == SD_MOUNTED &&
                    selection_generation == card.generation));
    if (accepted) {
        delete_target = visible_selection;
        action_generation = card.generation;
        pending_commands |= DELETE_NOTE;
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, DELETE_NOTE, eSetBits);
}

bool memos_internal_ready(void)
{
    portENTER_CRITICAL(&guard);
    bool ready = internal_ready && shutdown_state == OPEN;
    portEXIT_CRITICAL(&guard);
    return ready;
}

static size_t (*short_block)(int16_t *, size_t, bool, int);
static bool request_short_audio(unsigned command)
{
    if (!worker) return false;
    portENTER_CRITICAL(&guard);
    bool chime_over_prompt = false;
#if DAYLIGHT_STAGE >= 4
    /* Pause deliberate capture for a timer chime, then let the single audio
       worker close the microphone before opening the speaker. */
    chime_over_prompt = command == CHIME && prompt_block != NULL;
#endif
    bool busy = short_audio_busy;
    // A continuous strum can own the speaker for several seconds. Let an
    // expiring timer interrupt an effect at the next audio block.
    if (command == CHIME && short_block) busy = false;
    bool accepted = shutdown_state == OPEN && (state == MEMO_IDLE || chime_over_prompt) &&
                    !delete_target && !busy && !memo_alarm_busy(&daily_alarm);
    if (accepted) {
        if (chime_over_prompt) stop_requested = true;
        short_audio_busy = true;
        pending_commands |= command;
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, command, eSetBits);
    return accepted;
}

void memos_chime(void) { request_short_audio(CHIME); }

void memos_alarm_start(int volume_percent)
{
    if (!worker) return;
    int64_t deadline = esp_timer_get_time() + MEMOS_ALARM_TIMEOUT_MS * 1000LL;
    portENTER_CRITICAL(&guard);
    bool recording = state == MEMO_RECORDING;
#if DAYLIGHT_STAGE >= 4
    if (shutdown_state == OPEN) {
        if (!(prompt_context & MEMOS_PROMPT_ALARM_ACTIVE))
            prompt_context = (prompt_context + 2) | MEMOS_PROMPT_ALARM_ACTIVE;
        if (prompt_block) {
            stop_requested = true;
            recording = false; /* A shortcut never has a recording file to save. */
        }
    }
#endif
    bool accepted = shutdown_state == OPEN && volume_percent > 0 &&
                    memo_alarm_raise(&daily_alarm, recording, &stop_requested);
    if (accepted) {
        daily_alarm_volume = volume_percent;
        daily_alarm_deadline = deadline;
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, 1, eSetBits);
}

void memos_alarm_cancel(void)
{
    portENTER_CRITICAL(&guard);
    memo_alarm_cancel(&daily_alarm);
#if DAYLIGHT_STAGE >= 4
    prompt_context &= ~MEMOS_PROMPT_ALARM_ACTIVE;
#endif
    portEXIT_CRITICAL(&guard);
}

static bool alarm_stopped_recording(void)
{
    portENTER_CRITICAL(&guard);
    bool stopped_for_alarm = daily_alarm.stopped_recording;
    portEXIT_CRITICAL(&guard);
    return stopped_for_alarm;
}

static int short_request;
static size_t (*after_paw)(int16_t *,size_t,bool,int);
static int after_request;
bool memos_paw_step(int request)
{
    return memos_short_sound(paw_block,request);
}
static atomic_uint short_played;
unsigned memos_short_sounds(void) { return atomic_load(&short_played); }
bool memos_short_sound(size_t (*block)(int16_t *, size_t, bool, int), int request)
{
    if (!worker || !block) return false;
    portENTER_CRITICAL(&guard);
    bool ready = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !memo_alarm_busy(&daily_alarm);
    // Keep at most one reply while the last samples of a step drain.
    // Footsteps themselves never queue, and alarms always take priority.
    if(ready && short_audio_busy && short_block==paw_block && block!=paw_block && !after_paw) {
        after_paw=block;
        after_request=request;
        portEXIT_CRITICAL(&guard);
        return true;
    }
    bool accepted = ready && !short_audio_busy;
    if (accepted) {
        short_audio_busy = true;
        short_block = block;
        short_request = request;
        pending_commands |= SHORT;
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, SHORT, eSetBits);
    return accepted;
}

void memos_test_audio(void)
{
    if (!request_short_audio(AUDIO_TEST)) {
        puts("DL AUDIO busy");
        fflush(stdout);
    }
}

void memos_stop(void)
{
    portENTER_CRITICAL(&guard);
    if (state != MEMO_IDLE) stop_requested = true;
    portEXIT_CRITICAL(&guard);
}

void memos_status(view_t *view)
{
    sd_info_t card;
    sd_card_status(&card);
    portENTER_CRITICAL(&guard);
    bool valid = !selected_sd || (card.state == SD_MOUNTED && selection_generation == card.generation);
    bool reload = worker && selected_sd && selection_generation != card.generation && !storage_working &&
                  !(pending_commands & SCAN) && state == MEMO_IDLE && shutdown_state == OPEN;
    if (reload) pending_commands |= SCAN;
    view->memo_state = state;
    view->has_memo = valid && has_note;
    view->memo_index = valid ? visible_rank : 0;
    view->memo_count = valid ? visible_count : 0;
    view->memo_on_sd = selected_sd;
    view->memo_sd_ready = card.state == SD_MOUNTED;
    view->memo_level = visible_meter.level;
    view->memo_clipping = visible_meter.clipping;
    memcpy(view->memo_status, message, sizeof(view->memo_status));
    memcpy(view->memo_detail, visible_detail, sizeof(view->memo_detail));
    portEXIT_CRITICAL(&guard);
    if (reload) xTaskNotify(worker, SCAN, eSetBits);
}

#ifdef CONFIG_DAYLIGHT_EMODOT
// The Emo-Dot traces put ES7210 at 0x41, unlike the development kit's
// default 0x40. Verify the read-only chip ID before any codec writes or
// driving the amplifier. A missing ADC must not break speaker playback.
enum { EMODOT_MIC_ADDR = 0x41, EMODOT_DAC_ADDR = 0x18 };

static bool codec_present(bool recording)
{
    i2c_master_bus_handle_t bus = emodot_i2c();
    uint8_t addr = recording ? EMODOT_MIC_ADDR : EMODOT_DAC_ADDR;
    if (!bus || i2c_master_probe(bus, addr, 50) != ESP_OK) return false;
    const i2c_device_config_t config = {.dev_addr_length=I2C_ADDR_BIT_LEN_7, .device_address=addr,
                                        .scl_speed_hz=400000};
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &config, &dev) != ESP_OK) return false;
    uint8_t hi, lo, reg = recording ? 0x3d : 0xfd;
    bool ok = i2c_master_transmit_receive(dev, &reg, 1, &hi, 1, 50) == ESP_OK;
    ++reg;
    ok = ok && i2c_master_transmit_receive(dev, &reg, 1, &lo, 1, 50) == ESP_OK &&
         ((hi << 8) | lo) == (recording ? 0x7210 : 0x8311);
    i2c_master_bus_rm_device(dev);
    return ok;
}

static bool setup_amplifier_pin(void)
{
    // board_init already configured the pin. Keep it low during codec setup.
    return gpio_set_level(EMODOT_PA_EN, 0) == ESP_OK;
}
#else
// Set only the power and expander pins assigned to the CoreS3 audio path.
// Some bootloaders leave AW9523 P0.2 configured as an input (AW88298 reset).
static bool update_bits(i2c_master_dev_handle_t device, uint8_t reg, uint8_t mask, uint8_t bits)
{
    uint8_t value;
    if (i2c_master_transmit_receive(device, &reg, 1, &value, 1, 100) != ESP_OK) return false;
    if ((value & mask) == bits) return true;
    uint8_t command[] = {reg, (value & ~mask) | bits};
    return i2c_master_transmit(device, command, sizeof(command), 100) == ESP_OK;
}

static bool enable_audio_power_locked(void)
{
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK) return false;
    i2c_device_config_t config = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .scl_speed_hz = 400000,
                                  .device_address = 0x34};
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &config, &dev) != ESP_OK) return false;
    bool ok = update_bits(dev, 0x92, 0x1f, 13) && update_bits(dev, 0x93, 0x1f, 28) &&
              update_bits(dev, 0x94, 0x1f, 28) && update_bits(dev, 0x90, 0x07, 0x07); // ALDO1–3
    i2c_master_bus_rm_device(dev);
    config.device_address = 0x58;
    if (!ok || i2c_master_bus_add_device(bus, &config, &dev) != ESP_OK) return false;
    ok = update_bits(dev, 0x12, 4, 4) && update_bits(dev, 0x02, 4, 0) && update_bits(dev, 0x04, 4, 0);
    if (ok) {
        vTaskDelay(pdMS_TO_TICKS(20));
        ok = update_bits(dev, 0x02, 4, 4);
    }
    i2c_master_bus_rm_device(dev);
    if (ok) vTaskDelay(pdMS_TO_TICKS(10));
    return ok;
}

static bool enable_audio_power(void)
{
    board_pin_lock();
    bool ok = enable_audio_power_locked();
    board_pin_unlock();
    return ok;
}
#endif

/* On CoreS3 pin 0 carries the audio clock. The board's green light is taken to follow
   the same line, lit while it is low: it lights in download mode, which is
   that pin held low, and the power chip's own light is set off (register 69).
   Left on the pin, the clock held it low until the first sound and after that
   ran on, stopping and starting with every nap of the processor: a light
   that is on, then flickers. So the clock has the pin only while audio is
   open; otherwise the pin is as a reset leaves it, an input pulled high. */
static void clock_pin(bool driven)
{
    if (driven) {
        gpio_set_direction(BSP_I2S_MCLK, GPIO_MODE_OUTPUT);
        esp_rom_gpio_connect_out_signal(BSP_I2S_MCLK, i2s_periph_signal[I2S_NUM_1].mck_out_sig, false, false);
    } else {
        gpio_set_pull_mode(BSP_I2S_MCLK, GPIO_PULLUP_ONLY);
        gpio_set_direction(BSP_I2S_MCLK, GPIO_MODE_INPUT);
    }
}

static bool setup_audio_bus(bool recording)
{
    // Drive WCK/BCK/DOUT from I²S1 TX. I²S0 only observes the pad
    // clocks in slave mode when a recording or the explicit test needs input.
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (!(recording ? mic : speaker) && !codec_present(recording)) return false;
    if (!recording && !speaker && !setup_amplifier_pin()) return false;
#else
    if (!tx_chan && !enable_audio_power()) return false;
#endif
    for (int dir = 0; dir <= (int)recording; ++dir) {
        i2s_chan_handle_t *handle = dir ? &rx_chan : &tx_chan;
        if (*handle) continue;
        i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(dir ? I2S_NUM_0 : I2S_NUM_1,
                                                                dir ? I2S_ROLE_SLAVE : I2S_ROLE_MASTER);
        channel.dma_desc_num = 4;
        channel.dma_frame_num = 160;
        channel.auto_clear = true;
        if (i2s_new_channel(&channel, dir ? NULL : handle, dir ? handle : NULL) != ESP_OK) return false;
        const i2s_std_config_t bus = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BUS_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {.mclk=dir ? I2S_GPIO_UNUSED : BSP_I2S_MCLK, .bclk=BSP_I2S_SCLK, .ws=BSP_I2S_LCLK,
                         .dout=dir ? I2S_GPIO_UNUSED : BSP_I2S_DOUT, .din=dir ? BSP_I2S_DSIN : I2S_GPIO_UNUSED},
        };
        if (i2s_channel_init_std_mode(*handle, &bus) != ESP_OK) {
            i2s_del_channel(*handle);
            *handle = NULL;
            return false;
        }
        if (!dir) clock_pin(false);
    }
    return true;
}

static const audio_codec_if_t *new_codec(bool recording)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    i2c_master_bus_handle_t bus = emodot_i2c();
    if (!bus) return NULL;
    audio_codec_i2c_cfg_t i2c = {.port=I2C_NUM_0, .bus_handle=bus,
        .addr=(recording ? EMODOT_MIC_ADDR : EMODOT_DAC_ADDR) << 1};
#else
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK) return NULL;
    audio_codec_i2c_cfg_t i2c = {.port=BSP_I2C_NUM, .bus_handle=bus,
        .addr=recording ? ES7210_CODEC_DEFAULT_ADDR : AW88298_CODEC_DEFAULT_ADDR};
#endif
    const audio_codec_ctrl_if_t *control = audio_codec_new_i2c_ctrl(&i2c);
    if (!control) return NULL;
    const audio_codec_if_t *codec;
    if (recording) {
        // Use MIC1/2 only. Do not mix the speaker reference into voice.
        es7210_codec_cfg_t config = {.ctrl_if=control, .mic_selected=ES7210_SEL_MIC1|ES7210_SEL_MIC2};
        codec = es7210_codec_new(&config);
    } else {
#ifdef CONFIG_DAYLIGHT_EMODOT
        // The codec driver would enable PA at construction, before the
        // DAC level is set. Gate it explicitly in start_amp/stop_amp.
        es8311_codec_cfg_t config = {.ctrl_if=control, .codec_mode=ESP_CODEC_DEV_WORK_MODE_DAC,
                                     .pa_pin=-1, .use_mclk=true, .no_dac_ref=true};
        codec = es8311_codec_new(&config);
#else
        aw88298_codec_cfg_t config = {.ctrl_if=control, .reset_pin=-1};
        codec = aw88298_codec_new(&config);
#endif
    }
    if (!codec) audio_codec_delete_ctrl_if(control);
    return codec;
}

static int read_codec_reg(const audio_codec_if_t *codec, int reg)
{
    int value;
    return codec && codec->get_reg(codec, reg, &value) == ESP_CODEC_DEV_OK ? value : -1;
}

#ifdef CONFIG_DAYLIGHT_EMODOT
static bool start_amp(const audio_codec_if_t *codec)
{
    // Fixed DAC headroom. The existing per-stream PCM gains still control
    // playback, the independent Daily Alarm level and the volume slider.
    amp_ready = codec->enable(codec, true) == ESP_CODEC_DEV_OK &&
                codec->set_vol(codec, -6.0f) == ESP_CODEC_DEV_OK &&
                codec->mute(codec, false) == ESP_CODEC_DEV_OK &&
                read_codec_reg(codec, 0x32) > 0 && (read_codec_reg(codec, 0x31) & 0x60) == 0 &&
                gpio_set_level(EMODOT_PA_EN, 1) == ESP_OK;
    return amp_ready;
}

static bool stop_amp(const audio_codec_if_t *codec)
{
    bool ok = gpio_set_level(EMODOT_PA_EN, 0) == ESP_OK;
    if (codec->mute(codec, true) != ESP_CODEC_DEV_OK) ok = false;
    return codec->enable(codec, false) == ESP_CODEC_DEV_OK && ok;
}
#else
static int wait_amp_status(const audio_codec_if_t *codec, unsigned mask)
{
    int status = -1;
    for (int i = 0; i < 8; ++i) {
        status = read_codec_reg(codec, 0x01);
        if (status < 0 || (status & mask) == mask) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return status;
}

static bool start_amp(const audio_codec_if_t *codec)
{
    // AW88298 data sheet §Power-up: program the path muted, wake the PLL,
    // wait for lock, start the power stage, then release mute after switching.
    amp_ready = false;
    pll_source = 0;
    pll_status = class_d_status = -1;
    if (read_codec_reg(codec, 0x00) != 0x1852 || codec->set_reg(codec, 0x05, 0x0018) ||
        codec->set_reg(codec, 0x04, 0x4043) || codec->set_reg(codec, 0x06, 0x14c8) ||
        codec->set_reg(codec, 0x0c, 0x0c64) || codec->set_reg(codec, 0x61, 0x0673) ||
        codec->set_reg(codec, 0x04, 0x4042)) return false;
    pll_status = wait_amp_status(codec, 1);
    if (pll_status == 0 || (pll_status > 0 && !(pll_status & 1))) {
        // The AW88298 also supports WCK as its PLL reference (SYSCTRL.IPLL).
        if (codec->set_reg(codec, 0x04, 0x4043) || codec->set_reg(codec, 0x04, 0x404a)) return false;
        pll_source = 1;
        pll_status = wait_amp_status(codec, 1);
    }
    if (pll_status < 0) return false;
    if (!(pll_status & 1)) return true; // Keep the stage muted but allow electrical diagnostics.
    if (codec->set_reg(codec, 0x04, pll_source ? 0x4048 : 0x4040)) return false;
    class_d_status = wait_amp_status(codec, 0x101);
    if (class_d_status < 0) return false;
    if ((class_d_status & 0x101) != 0x101) return true;
    if (codec->mute(codec, false) != ESP_CODEC_DEV_OK) return false;
    amp_ready = read_codec_reg(codec, 0x06) == 0x14c8 && read_codec_reg(codec, 0x0c) == 0x0c64 &&
                read_codec_reg(codec, 0x05) == 0x0008;
    return amp_ready;
}

#endif

static bool close_path(bool recording)
{
    const audio_codec_if_t *codec = recording ? mic : speaker;
#ifdef CONFIG_DAYLIGHT_EMODOT
    bool ok = codec && (recording ? codec->enable(codec, false) == ESP_CODEC_DEV_OK : stop_amp(codec));
#else
    bool ok = codec && (recording ? codec->enable(codec, false) == ESP_CODEC_DEV_OK :
                                    codec->mute(codec, true) == ESP_CODEC_DEV_OK &&
                                    codec->set_reg(codec, 0x04, 0x4003) == ESP_CODEC_DEV_OK);
#endif
    if (recording) {
        if (mic_running && i2s_channel_disable(rx_chan) != ESP_OK) ok = false;
        mic_running = false;
    } else speaker_running = false;
    if (!mic_running && !speaker_running && tx_running) {
        if (i2s_channel_disable(tx_chan) != ESP_OK) ok = false;
        tx_running = false;
        clock_pin(false);
    }
    return ok;
}

static bool open_audio(bool recording)
{
    if (!setup_audio_bus(recording)) return false;
    if (!tx_running) {
        clock_pin(true);
        if (i2s_channel_enable(tx_chan) != ESP_OK) {
            clock_pin(false);
            return false;
        }
        tx_running = true; // TX owns BCLK, WCK and MCLK even for mic-only recording.
    }
    const audio_codec_if_t **slot = recording ? &mic : &speaker;
    if (!*slot) *slot = new_codec(recording);
    const audio_codec_if_t *codec = *slot;
    esp_codec_dev_sample_info_t fmt = {.sample_rate=BUS_RATE, .channel=2, .bits_per_sample=16};
    bool ok = codec && codec->set_fs(codec, &fmt) == ESP_CODEC_DEV_OK &&
              (!recording || codec->enable(codec, true) == ESP_CODEC_DEV_OK);
    if (ok && recording) {
        ok = (!codec->mute_mic || codec->mute_mic(codec, false) == ESP_CODEC_DEV_OK) &&
             codec->set_mic_gain(codec, 30.0f) == ESP_CODEC_DEV_OK &&
             (read_codec_reg(codec, 0x43) & 0x1f) == 0x1a && (read_codec_reg(codec, 0x44) & 0x1f) == 0x1a &&
             i2s_channel_enable(rx_chan) == ESP_OK;
        mic_running = ok;
    } else if (ok) {
        ok = start_amp(codec);
        speaker_running = ok;
    }
    if (!ok) close_path(recording);
    return ok;
}

static bool write_frames(size_t bytes)
{
    size_t sent = 0;
    return i2s_channel_write(tx_chan, stereo_out, bytes, &sent, 300) == ESP_OK && sent == bytes;
}

static bool read_mic_for(int milliseconds)
{
    size_t read = 0;
    if (i2s_channel_read(rx_chan, stereo_in, sizeof(stereo_in), &read, milliseconds) != ESP_OK ||
        read != sizeof(stereo_in)) return false;
    for (int i = 0; i < BLOCK; ++i) {
        int frame = i * BUS_BLOCK / BLOCK;
        samples[i] = ((int)stereo_in[2*frame] + stereo_in[2*frame+2]) / 2;
        right_mic[i] = ((int)stereo_in[2*frame+1] + stereo_in[2*frame+3]) / 2;
    }
    return true;
}

static bool read_mic(void) { return read_mic_for(300); }

#if DAYLIGHT_STAGE >= 4
_Static_assert((int)BLOCK == (int)VOICE_SHORTCUT_BLOCK, "Audio blocks must match the shortcut recognizer");

static bool prompt_held(void)
{
    portENTER_CRITICAL(&guard);
    bool held = !prompt_released && !stop_requested;
    portEXIT_CRITICAL(&guard);
    return held && esp_timer_get_time() < prompt_deadline;
}

static void capture_prompt(void)
{
    bool opened = prompt_held() && open_audio(true);
    bool ok = opened;
    portENTER_CRITICAL(&guard);
    prompt_ready = opened;
    portEXIT_CRITICAL(&guard);
    memo_mix_t mix = {0};
    for (unsigned frame = 0; ok && frame < VOICE_SHORTCUT_FRAMES && prompt_held(); ++frame) {
        int64_t remaining = prompt_deadline - esp_timer_get_time();
        if (remaining < 40000) break;
        ok = read_mic_for(40);
        if (ok && prompt_held()) {
            memo_capture_mix(&mix, samples, right_mic, BLOCK);
            prompt_block(samples);
        }
    }
    if (opened) ok = close_path(true) && ok;
    memset(samples, 0, sizeof(samples));
    memset(right_mic, 0, sizeof(right_mic));
    memset(stereo_in, 0, sizeof(stereo_in));
    portENTER_CRITICAL(&guard);
    ok = ok && !stop_requested;
    memos_prompt_end_t done = prompt_done;
    prompt_block = NULL;
    prompt_done = NULL;
    prompt_ready = false;
    state = MEMO_IDLE;
    portEXIT_CRITICAL(&guard);
    done(ok);
}
#endif

typedef struct {
    memo_mix_t mix;
    unsigned clip_until;
    uint8_t peak;
} capture_meter_t;

static bool read_voice(capture_meter_t *capture, unsigned blocks)
{
    if (!read_mic()) return false;
    memo_meter_t meter = memo_recording_mix(&capture->mix, samples, right_mic, BLOCK);
    /* Resampling can hide a brief overload. The indicator uses the original
       I2S input as well as the mixed stream. */
    for (size_t i = 0; !meter.clipping && i < 2 * BUS_BLOCK; ++i)
        if (abs((int)stereo_in[i]) >= 32700) meter.clipping = true;
    if (meter.clipping) capture->clip_until = blocks + 25;
    if (meter.level > capture->peak) capture->peak = meter.level;
    if (blocks % 5 == 0) {
        portENTER_CRITICAL(&guard);
        visible_meter = (memo_meter_t){.level = capture->peak, .clipping = blocks < capture->clip_until};
        portEXIT_CRITICAL(&guard);
        capture->peak = 0;
    }
    return true;
}

static bool write_scaled_mono(const int16_t *input, size_t count, int gain)
{
    size_t frames = (count * BUS_BLOCK + BLOCK - 1) / BLOCK;
    for (size_t frame = 0; frame < frames; ++frame) {
        size_t pos = frame * BLOCK;
        size_t i = pos / BUS_BLOCK;
        int fraction = pos % BUS_BLOCK;
        int next = i + 1 < count ? input[i+1] : input[i];
        int16_t value = (int16_t)(input[i] + (next - input[i]) * fraction / BUS_BLOCK);
        stereo_out[2*frame] = stereo_out[2*frame+1] = (int16_t)((int)value * gain / 32768);
    }
    return write_frames(frames * 2 * sizeof(int16_t));
}

static bool write_mono(const int16_t *input, size_t count)
{
    portENTER_CRITICAL(&guard);
    int gain = output_gain;
    portEXIT_CRITICAL(&guard);
    return write_scaled_mono(input, count, gain);
}

static bool close_speaker(bool drain)
{
    bool ok = true;
    // The DMA descriptors can outlive the final successful write. Feed
    // 100 ms of silence before powering down so the last syllable actually plays.
    if (drain) {
        memset(stereo_out, 0, sizeof(stereo_out));
        for (int i = 0; i < 5 && ok; ++i)
            ok = write_frames(sizeof(stereo_out));
    }
    return close_path(false) && ok;
}

static bool chime_permitted(void)
{
    portENTER_CRITICAL(&guard);
    bool permitted = shutdown_state == OPEN && !memo_alarm_busy(&daily_alarm);
    if (pending_commands & CHIME) permitted = false;
    portEXIT_CRITICAL(&guard);
    return permitted;
}

static bool completion_chime(void)
{
    if (!chime_permitted() || !open_audio(false)) return false;
    if (!amp_ready) { close_speaker(false); return false; }
    bool ok = true;
    for (int block = 0; block < 12 && ok && chime_permitted(); ++block) {
        float hz = block < 6 ? 660.0f : 880.0f;
        for (int i = 0; i < BLOCK; ++i) {
            int j = (block % 6) * BLOCK + i;
            float envelope = fminf(1.0f, fminf(j, 6*BLOCK - 1-j) / BLOCK);
            samples[i] = (int16_t)(6000.0f * envelope * sinf(j * hz * 6.2831853f / RATE));
        }
        ok = write_mono(samples, BLOCK);
    }
    bool completed = ok && chime_permitted();
    return close_speaker(completed) && completed;
}

static bool alarm_audible(int64_t deadline)
{
    if (esp_timer_get_time() >= deadline) return false;
    portENTER_CRITICAL(&guard);
    bool audible = memo_alarm_audible(&daily_alarm);
    portEXIT_CRITICAL(&guard);
    return audible;
}

static void play_alarm_burst(int peak, int64_t deadline)
{
    enum { PULSES = 3, PULSE_BLOCKS = 14, TONE_BLOCKS = 9, FADE = BLOCK / 2 };
    if (!alarm_audible(deadline) || !open_audio(false)) return;
    bool ok = amp_ready;
    for (unsigned block = 0; block < PULSES * PULSE_BLOCKS && ok && alarm_audible(deadline); ++block) {
        unsigned slot = block % PULSE_BLOCKS;
        if (slot < TONE_BLOCKS) {
            float hz = block / PULSE_BLOCKS == 1 ? 740.0f : 1040.0f;
            for (unsigned i = 0; i < BLOCK; ++i) {
                unsigned j = slot * BLOCK + i;
                float envelope = fminf(1.0f, fminf(j, TONE_BLOCKS * BLOCK - 1 - j) / FADE);
                samples[i] = (int16_t)(peak * envelope * sinf(j * hz * 6.2831853f / RATE));
            }
        } else memset(samples, 0, sizeof(samples));
        /* The selected alarm level already sets a bounded peak. Media volume
           applies only to write_mono(), and amplifier settings stay fixed. */
        ok = write_scaled_mono(samples, BLOCK, 32768);
    }
    close_speaker(ok && alarm_audible(deadline));
}

static bool play_pending_alarm(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&guard);
    if (daily_alarm.pending && now >= daily_alarm_deadline) memo_alarm_cancel(&daily_alarm);
    bool claimed = shutdown_state == OPEN && memo_alarm_claim(&daily_alarm, state == MEMO_RECORDING);
    int volume = daily_alarm_volume;
    int64_t deadline = daily_alarm_deadline;
    portEXIT_CRITICAL(&guard);
    if (!claimed) return false;
    for (unsigned burst = 0; alarm_audible(deadline); ++burst) {
        int64_t next = esp_timer_get_time() + MEMO_ALARM_BURST_INTERVAL_MS * 1000LL;
        play_alarm_burst(memo_alarm_peak(volume, burst), deadline);
        /* Sleep with the codec off. Leave task notifications for actual audio
           and shutdown commands when the worker returns to its mailbox. */
        while (esp_timer_get_time() < next && alarm_audible(deadline)) vTaskDelay(pdMS_TO_TICKS(40));
    }
    portENTER_CRITICAL(&guard);
    memo_alarm_finish(&daily_alarm);
    portEXIT_CRITICAL(&guard);
    return true;
}

/* Leave the existing read cursor or stream generator in place. Draining the
   current output first preserves submitted blocks across the codec switch. */
static bool pause_playback_for_alarm(bool *opened)
{
    portENTER_CRITICAL(&guard);
    bool pending = daily_alarm.pending;
    portEXIT_CRITICAL(&guard);
    if (!pending) return true;
    bool closed = !*opened || close_speaker(true);
    *opened = false;
    play_pending_alarm();
    if (!closed || stopped()) return closed;
    *opened = open_audio(false);
    return *opened && amp_ready;
}

/* One-shots are capped at five seconds. The toy mixer has its own idle
   cutoff and can bridge an uninterrupted stream of gestures. */
static bool short_sound(void)
{
    portENTER_CRITICAL(&guard);
    size_t (*block)(int16_t *, size_t, bool, int) = short_block;
    int request = short_request;
    portEXIT_CRITICAL(&guard);
    if (!block || !chime_permitted() || !open_audio(false)) return false;
    if (!amp_ready) { close_speaker(false); return false; }
    bool ok = true;
#if DAYLIGHT_STAGE >= 4
    bool toys = block == fidget_pcm;
#else
    bool toys = false;
#endif
    for (unsigned i = 0; ok && (toys || i < 250) && chime_permitted(); ++i) {
        size_t made = block(samples, BLOCK, i == 0, request);
        if (!made) break;
        if (made < BLOCK) memset(samples + made, 0, (BLOCK - made) * sizeof(samples[0]));
        ok = write_mono(samples, BLOCK);
        if (made < BLOCK) break;
    }
    bool completed = ok && chime_permitted();
    // The mixer already streams 125 ms of interruptible silence at the tail.
    // An extra hardware drain here would block a new tap for another 100 ms.
    return close_speaker(completed && !toys) && completed;
}

static float tone_amplitude(const int16_t *input, float coefficient)
{
    // Goertzel amplitude at an integer bin of the 441-sample window, in PCM units.
    float prev = 0, prev2 = 0;
    for (int i = 0; i < BLOCK; ++i) {
        float next = input[i] + coefficient * prev - prev2;
        prev2 = prev;
        prev = next;
    }
    return (2.0f / BLOCK) * sqrtf(fmaxf(0, prev*prev + prev2*prev2 - coefficient*prev*prev2));
}

static unsigned pad_frequency(int pin)
{
    // PCNT taps the input pad through the GPIO matrix while I²S keeps the
    // output routed. Count rising edges in hardware to avoid CPU aliasing.
    pcnt_unit_handle_t unit = NULL;
    pcnt_channel_handle_t chan = NULL;
    pcnt_unit_config_t cfg = {.low_limit=-32768, .high_limit=32767};
    pcnt_chan_config_t input = {.edge_gpio_num=pin, .level_gpio_num=-1};
    unsigned hz = 0;
    if (pcnt_new_unit(&cfg, &unit) != ESP_OK) return 0;
    if (pcnt_new_channel(unit, &input, &chan) == ESP_OK &&
        pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD) == ESP_OK &&
        pcnt_unit_enable(unit) == ESP_OK) {
        if (pcnt_unit_start(unit) == ESP_OK) {
            int count = 0;
            int64_t start = esp_timer_get_time();
            esp_rom_delay_us(1500);
            int64_t elapsed = esp_timer_get_time() - start;
            pcnt_unit_stop(unit);
            if (pcnt_unit_get_count(unit, &count) == ESP_OK && elapsed && count > 0)
                hz = (unsigned)((int64_t)count * 1000000 / elapsed);
        }
        pcnt_unit_disable(unit);
    }
    if (chan) pcnt_del_channel(chan);
    pcnt_del_unit(unit);
    return hz;
}

enum { TEST_TONE = 110 }; /* of 32767: 36 dB under the level it used to play at */

static void test_audio_paths(void)
{
    const float hz[2] = {900.0f, 1500.0f};
    float bins[2][3][2] = {0};
    float coefficients[] = {2*cosf(6.2831853f*hz[0]/RATE), 2*cosf(6.2831853f*hz[1]/RATE)};
    int peak = 0, low = INT16_MAX, high = INT16_MIN, status[3] = {-1,-1,-1};
    unsigned sent_blocks = 0, captured_blocks = 0;
    bool output_open = open_audio(false);
#ifdef CONFIG_DAYLIGHT_EMODOT
    int amp_vol = read_codec_reg(speaker, 0x32), control = read_codec_reg(speaker, 0x31);
    int format = read_codec_reg(speaker, 0x09);
#else
    int chip_id = read_codec_reg(speaker, 0), amp_vol = read_codec_reg(speaker, 0x0c);
    int control = read_codec_reg(speaker, 0x04), format = read_codec_reg(speaker, 0x06);
    int vbat = -1, pvdd = -1;
#endif
    unsigned edges[4] = {0};
    int solo = -1;
    if (output_open) {
        memset(stereo_out, 0, sizeof(stereo_out));
        for (int i = 0; i < 5; ++i) write_frames(sizeof(stereo_out));
        solo = read_codec_reg(speaker, 1);
    }
    bool input_open = open_audio(true);
    bool tx = output_open, rx = input_open;
    for (int phase = 0; phase < 3 && (rx || tx); ++phase) {
        // Both tones have an integral number of cycles per block. They are
        // played quietly: at 7000 they were loud in a room and overdrove the
        // microphones, and the microphones hear this level with room to spare.
        for (int i = 0; i < BUS_BLOCK; ++i) {
            int16_t value = phase ? (int16_t)(TEST_TONE*sinf(6.2831853f * hz[phase-1] * i/BUS_RATE)) : 0;
            stereo_out[2*i] = stereo_out[2*i+1] = value;
        }
        for (int b = 0; b < 22 && (rx || tx); ++b) {
            if (tx) tx = write_frames(sizeof(stereo_out));
            if (rx) rx = read_mic();
            if (tx) ++sent_blocks;
            if (rx) ++captured_blocks;
            if (b == 18) status[phase] = read_codec_reg(speaker, 1);
            if (b == 18 && phase == 1 && tx) {
                edges[0] = pad_frequency(BSP_I2S_SCLK);
                edges[1] = pad_frequency(BSP_I2S_LCLK);
                edges[2] = pad_frequency(BSP_I2S_DOUT);
                edges[3] = pad_frequency(BSP_I2S_MCLK); /* the clock has its pin while audio is open */
#ifndef CONFIG_DAYLIGHT_EMODOT
                vbat = read_codec_reg(speaker, 0x12);
                pvdd = read_codec_reg(speaker, 0x14);
#endif
            }
            if (!rx || b < 12) continue; // Allow the full RX/TX DMA paths to settle.
            for (int i = 0; i < BLOCK; ++i) {
                int v = samples[i];
                if (v < low) low = v;
                if (v > high) high = v;
                if (abs(v) > peak) peak = abs(v);
            }
            for (int k = 0; k < 2; ++k) {
                bins[0][phase][k] += 0.1f * tone_amplitude(samples, coefficients[k]);
                bins[1][phase][k] += 0.1f * tone_amplitude(right_mic, coefficients[k]);
            }
        }
    }
    if (input_open) rx = close_path(true) && rx && high > low;
    if (output_open) tx = close_speaker(tx) && tx;
    memset(stereo_in, 0, sizeof(stereo_in));
    memset(samples, 0, sizeof(samples));
    memset(right_mic, 0, sizeof(right_mic));
    int lane = 0;
    bool acoustic = false;
    for (int ch = 0; ch < 2; ++ch) {
        bool matched = rx && tx && amp_ready;
        for (int k = 0; k < 2; ++k) {
            float floor = fmaxf(bins[ch][0][k], bins[ch][2-k][k]);
            if (bins[ch][k+1][k] < fmaxf(12, 3.2f * floor)) matched = false;
        }
        if (matched) { acoustic = true; lane = ch; break; }
    }
#ifdef CONFIG_DAYLIGHT_EMODOT
    printf("DL AUDIO mic=%s peak=%d speaker=%s acoustic=%s mic_lane=%d ambient=%.0f,%.0f tones=%.0f,%.0f "
           "off=%.0f,%.0f right=%.0f,%.0f codec=ES8311 ctrl=%02x fmt=%02x vol=%02x solo=%02x "
           "live=%02x,%02x,%02x clock_hz=%u,%u,%u tx_bytes=%u rx_bytes=%u mclk_hz=%u\n",
           rx?"ok":"failed", peak, tx && amp_ready?"ok":"failed", acoustic?"ok":"failed", lane+1,
           bins[lane][0][0], bins[lane][0][1], bins[lane][1][0], bins[lane][2][1],
           bins[lane][2][0], bins[lane][1][1], bins[1][1][0], bins[1][2][1],
           control, format, amp_vol, solo, status[0], status[1], status[2], edges[0], edges[1], edges[2],
           sent_blocks*(unsigned)sizeof(stereo_out), captured_blocks*(unsigned)sizeof(stereo_in), edges[3]);
#else
    printf("DL AUDIO mic=%s peak=%d speaker=%s acoustic=%s mic_lane=%d ambient=%.0f,%.0f tones=%.0f,%.0f "
           "off=%.0f,%.0f right=%.0f,%.0f chip=%04x ctrl=%04x fmt=%04x vol=%04x vbat=%x pvdd=%x "
           "solo=%04x live=%04x,%04x,%04x pll=%04x,%d switch=%04x clock_hz=%u,%u,%u tx_bytes=%u rx_bytes=%u mclk_hz=%u\n",
           rx?"ok":"failed", peak, tx && amp_ready?"ok":"failed", acoustic?"ok":"failed", lane+1,
           bins[lane][0][0], bins[lane][0][1], bins[lane][1][0], bins[lane][2][1],
           bins[lane][2][0], bins[lane][1][1], bins[1][1][0], bins[1][2][1], chip_id,
           control, format, amp_vol, vbat, pvdd, solo, status[0], status[1], status[2], pll_status, pll_source, class_d_status, edges[0], edges[1], edges[2],
           sent_blocks*(unsigned)sizeof(stereo_out), captured_blocks*(unsigned)sizeof(stereo_in), edges[3]);
#endif
    fflush(stdout);
}

static void note_path(char *path, size_t capacity, const char *directory, int number)
{
    snprintf(path, capacity, "%s/N%07d.WAV", directory, number);
}

typedef struct {
    int first, last, previous, next, count, rank;
    bool found;
} catalog_t;

static bool scan_notes(const char *directory, int selected, catalog_t *index)
{
    *index = (catalog_t){0};
    DIR *dir = opendir(directory);
    if (!dir) return errno == ENOENT;
    struct dirent *file;
    errno = 0;
    while ((file = readdir(dir)) != NULL) {
        const char *name = file->d_name;
        if ((name[0] != 'N' && name[0] != 'n') || strlen(name) != 12 ||
            strcasecmp(name + 8, ".wav") || file->d_type == DT_DIR) continue;
        int number = 0;
        for (int i = 1; i < 8; ++i) {
            if (name[i] < '0' || name[i] > '9') { number = 0; break; }
            number = number * 10 + name[i] - '0';
        }
        if (!number) continue;
        ++index->count;
        if (!index->first || number < index->first) index->first = number;
        if (number > index->last) index->last = number;
        if (number <= selected) ++index->rank;
        if (number == selected) index->found = true;
        if (number < selected && number > index->previous) index->previous = number;
        if (number > selected && (!index->next || number < index->next)) index->next = number;
    }
    bool ok = errno == 0;
    closedir(dir);
    return ok;
}

static bool sync_stream(FILE *file) { return fflush(file) == 0 && fsync(fileno(file)) == 0; }

// Publish only after the updated header and audio are safely closed. FAT rename to a
// distinct sequence number retains earlier notes even when power fails mid-recording.
static int reserve_number(int floor)
{
    int32_t high = settings_int("daylight_memos", "highest", 0);
    if (high < floor) high = floor;
    if (high < 0 || high >= MEMO_LAST_NUMBER) return 0;
    ++high;
    /* The number must be on the flash before a file takes it. */
    return settings_set_int("daylight_memos", "highest", high) && settings_flush() ? high : 0;
}

static bool finish_file(FILE *file, uint32_t bytes, int *latest)
{
    memo_wav_t header = memo_wav_header(bytes);
    bool ok = fseek(file, 0, SEEK_SET) == 0 &&
              fwrite(&header, sizeof(header), 1, file) == 1 && sync_stream(file);
    if (fclose(file) != 0 || !ok) return false;
    char path[96];
    int number = reserve_number(*latest);
    if (!number) return false;
    note_path(path, sizeof(path), NOTE_DIR, number);
    if (rename(PENDING_PATH, path) != 0) return false;
    *latest = number;
    return true;
}

static bool quarantine_partial(void)
{
    // Keep unrecognizable power-loss fragments. They must not block future recording.
    char path[96];
    struct stat statbuf;
    for (unsigned i = 0; i < 1000; ++i) {
        snprintf(path, sizeof(path), NOTE_DIR "/BAD%03u.TMP", i);
        if (stat(path, &statbuf) == 0) continue;
        return errno == ENOENT && rename(PENDING_PATH, path) == 0;
    }
    return false;
}

static void show_progress(const char *verb, uint32_t elapsed, uint32_t duration, bool available)
{
        char detail[32], shown[48];
    snprintf(detail, sizeof(detail), "%s %u:%02u / %u:%02u", verb,
             (unsigned)(elapsed / 60), (unsigned)(elapsed % 60),
             (unsigned)(duration / 60), (unsigned)(duration % 60));
    snprintf(shown, sizeof(shown), "%s %u:%02u / %u:%02u", tr(verb),
             (unsigned)(elapsed / 60), (unsigned)(elapsed % 60),
             (unsigned)(duration / 60), (unsigned)(duration % 60));
    publish_shown(detail, shown, available);
}

static bool recover_pending(int *latest)
{
    FILE *file = fopen(PENDING_PATH, "rb+");
    if (!file) return errno == ENOENT;
    memo_wav_t header;
    struct stat info;
    if (stat(PENDING_PATH, &info) != 0) { fclose(file); return false; }
    if (info.st_size <= sizeof(header)) {
        fclose(file);
        return unlink(PENDING_PATH) == 0;
    }
    uint32_t bytes = info.st_size - sizeof(header);
    if (info.st_size > sizeof(header) + MEMO_INTERNAL_BYTES || fread(&header, sizeof(header), 1, file) != 1 ||
        !memo_wav_valid(header)) {
        fclose(file);
        return quarantine_partial();
    }
    if (bytes & 1) {
        --bytes;
        if (!bytes || ftruncate(fileno(file), sizeof(header) + bytes) != 0) {
            fclose(file);
            return quarantine_partial();
        }
    }
    return finish_file(file, bytes, latest);
}

static const char *record_note(int *latest)
{
    if (*latest >= MEMO_LAST_NUMBER) return N_("Note directory is full");
    if (mkdir(NOTE_DIR, 0777) != 0 && errno != EEXIST) return N_("Cannot create note directory");
    if (stopped()) return N_("Recording canceled");
    uint64_t total, free_bytes;
    if (esp_vfs_fat_info(INTERNAL_MOUNT, &total, &free_bytes) != ESP_OK) return N_("Cannot check free space");
    if (free_bytes < RESERVED_BYTES + sizeof(samples)) return N_("Storage full");
    uint32_t limit = free_bytes - RESERVED_BYTES < MEMO_INTERNAL_BYTES ? free_bytes - RESERVED_BYTES : MEMO_INTERNAL_BYTES;
    limit -= limit % sizeof(samples);
    if (!open_audio(true)) return N_("Microphone unavailable");
    memo_wav_t header = memo_wav_header(0);
    FILE *file = fopen(PENDING_PATH, "wb");
    bool ok = file && fwrite(&header, sizeof(header), 1, file) == 1;
    if (file && !ok) storage_write_failed = true;
    uint32_t bytes = 0;
    unsigned blocks = 0;
    capture_meter_t capture = {0};
    show_progress(N_("Rec"), 0, limit / (2*RATE), *latest > 0);
    while (ok && !stopped() && bytes < limit) {
        ok = read_voice(&capture, blocks);
        if (ok && fwrite(samples, sizeof(samples), 1, file) != 1) {
            storage_write_failed = true;
            ok = false;
        }
        if (ok) {
            bytes += sizeof(samples);
            ++blocks;
            if (blocks % 50 == 0) show_progress(N_("Rec"), bytes / (2*RATE), limit / (2*RATE), *latest > 0);
            if (blocks % 100 == 0 && !sync_stream(file)) {
                storage_write_failed = true;
                ok = false;
            }
        }
    }
    bool alarm_saved = bytes < limit && alarm_stopped_recording();
    close_path(true);
    if (!file) return N_("Cannot create note");
    if (!ok || !bytes) {
        if (fclose(file) != 0) storage_write_failed = true;
        if (!bytes && unlink(PENDING_PATH) != 0) storage_write_failed = true;
        return ok ? N_("Recording canceled") : N_("Recording interrupted");
    }
    if (!finish_file(file, bytes, latest)) {
        storage_write_failed = true;
        return N_("Could not finish note");
    }
    if (alarm_saved) return N_("Alarm stopped recording. Note saved.");
    return bytes == limit && limit < MEMO_INTERNAL_BYTES ? N_("Note saved; storage nearly full") : N_("Note saved");
}

enum { CAPTURE_BYTES = BLOCK * sizeof(int16_t), CARD_BATCH = CAPTURE_BYTES * 8, CARD_QUEUE = CAPTURE_BYTES * 50 + 1 };
typedef struct {
    StaticSemaphore_t started, finished;
    SemaphoreHandle_t start_signal, finish_signal;
    StaticStreamBuffer_t buffer;
    StreamBufferHandle_t pcm;
    atomic_bool capture_ended, writer_ended;
    uint32_t generation, limit;
    int floor, saved;
    const char *result;
    uint8_t *batch;
} card_capture_t;

static FILE *card_capture_open(card_capture_t *capture, int *number)
{
    if (stopped()) return NULL;
    memo_archive_state_t archive = memo_archive_open(CARD_NOTE_DIR, true);
    if (archive != MEMO_ARCHIVE_READY) {
        capture->result = archive == MEMO_ARCHIVE_OCCUPIED ? N_("SD folder DAYMEMOS is already in use") : N_("Cannot open SD note folder");
        return NULL;
    }
    uint32_t limit = MEMO_CARD_BYTES;
    uint64_t free_bytes;
    /* A cold FatFs free-space scan can block audio servicing. If the count
       is unknown, keep the normal time limit and let write errors stop the
       capture, leaving the synced data available for recovery. */
    if (sd_card_cached_free_bytes(&free_bytes)) {
        if (free_bytes < RESERVED_BYTES + CAPTURE_BYTES) {
            capture->result = N_("Storage full");
            return NULL;
        }
        uint64_t available = free_bytes - RESERVED_BYTES;
        if (available < limit) limit = (uint32_t)available;
    }
    if (stopped()) return NULL;
    FILE *file = memo_archive_begin(CARD_NOTE_DIR, capture->floor, number);
    if (file && sync_stream(file)) {
        capture->limit = limit - limit % CAPTURE_BYTES;
        return file;
    }
    if (file) { fclose(file); storage_write_failed = true; }
    capture->result = N_("Cannot create SD note");
    return NULL;
}

static void card_capture_write(void *context)
{
    card_capture_t *capture = context;
    capture->result = N_("Recording canceled");
    bool locked = sd_card_acquire(capture->generation, 1500);
    if (!locked) capture->result = N_("Card changed, removed or busy");
    int number;
    FILE *file = locked ? card_capture_open(capture, &number) : NULL;
    xSemaphoreGive(capture->start_signal);
    if (file) {
        uint32_t bytes = 0, committed = 0;
        bool ok = true;
        while (ok) {
            bool ended = atomic_load(&capture->capture_ended);
            size_t count = xStreamBufferReceive(capture->pcm, capture->batch, CARD_BATCH,
                                                ended ? 0 : pdMS_TO_TICKS(100));
            if (!count && ended) break;
            if (!count) continue;
            ok = fwrite(capture->batch, 1, count, file) == count;
            if (!ok) break;
            bytes += count;
            if (bytes - committed >= 4 * RATE) {
                ok = sync_stream(file);
                if (ok) committed = bytes;
            }
        }
        if (ok) ok = memo_archive_finish(CARD_NOTE_DIR, file, number, bytes);
        else fclose(file);
        if (ok && bytes) {
            capture->saved = number;
            capture->result = bytes == capture->limit && bytes < MEMO_CARD_BYTES - CAPTURE_BYTES ?
                    N_("Note saved; storage nearly full") : N_("Note saved");
        } else if (!ok) {
            storage_write_failed = true;
            capture->result = N_("SD note interrupted; reopen SD to recover");
        }
    }
    if (locked) sd_card_release();
    atomic_store(&capture->writer_ended, true);
    xSemaphoreGive(capture->finish_signal);
    vTaskDelete(NULL);
}

static const char *record_card_note(uint32_t generation, int *latest)
{
    if (stopped()) return N_("Recording canceled");
    uint8_t *buffer = heap_caps_malloc(CARD_QUEUE + CARD_BATCH, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buffer) return N_("SD audio buffer unavailable");
    /* Keep scheduler objects and cross-core flags in the internal task stack.
       Only sample data lives in PSRAM. */
    card_capture_t recording = {0};
    card_capture_t *capture = &recording;
    capture->batch = buffer + CARD_QUEUE;
    capture->generation = generation;
    capture->floor = *latest;
    capture->start_signal = xSemaphoreCreateBinaryStatic(&capture->started);
    capture->finish_signal = xSemaphoreCreateBinaryStatic(&capture->finished);
    capture->pcm = xStreamBufferCreateStatic(CARD_QUEUE, CAPTURE_BYTES * 4, buffer, &capture->buffer);
    if (xTaskCreate(card_capture_write, "memo-sd-write", 5120, capture, 4, NULL) != pdPASS) {
        free(buffer);
        return N_("SD audio writer unavailable");
    }
    xSemaphoreTake(capture->start_signal, portMAX_DELAY);
    const char *interruption = NULL;
    bool alarm_saved = false;
    if (capture->limit && !stopped()) {
        if (!open_audio(true)) interruption = N_("Microphone unavailable");
        else {
            capture_meter_t meter = {0};
            uint32_t bytes = 0;
            unsigned blocks = 0;
            show_progress(N_("Rec"), 0, capture->limit / (2 * RATE), *latest > 0);
            while (!stopped() && bytes < capture->limit && !atomic_load(&capture->writer_ended)) {
                if (!read_voice(&meter, blocks)) {
                    interruption = N_("Microphone interrupted");
                    break;
                }
                /* A blocked SD write must never silently drop PCM samples. */
                if (xStreamBufferSpacesAvailable(capture->pcm) < CAPTURE_BYTES ||
                    xStreamBufferSend(capture->pcm, samples, CAPTURE_BYTES, 0) != CAPTURE_BYTES) {
                    interruption = N_("SD card too slow");
                    break;
                }
                bytes += CAPTURE_BYTES;
                if (++blocks % 50 == 0)
                    show_progress(N_("Rec"), bytes / (2 * RATE), capture->limit / (2 * RATE), *latest > 0);
            }
            alarm_saved = !interruption && bytes < capture->limit && alarm_stopped_recording();
            if (!close_path(true) && !interruption) interruption = N_("Microphone interrupted");
        }
    }
    atomic_store(&capture->capture_ended, true);
    xSemaphoreTake(capture->finish_signal, portMAX_DELAY);
    const char *result = capture->result;
    if (capture->saved) {
        *latest = capture->saved;
        if (alarm_saved) result = N_("Alarm stopped recording. Note saved.");
        else if (interruption) result = N_("Recording stopped early; note saved");
    } else if (interruption && !storage_write_failed) result = interruption;
    free(buffer);
    return result;
}

bool memos_pcm_levels(FILE *file, uint32_t bytes, unsigned *peak, unsigned *rms)
{
    if (!file || !peak || !rms || !bytes || bytes > MEMO_CARD_BYTES || bytes % sizeof(int16_t)) return false;
    long start = ftell(file);
    if (start < 0) return false;
    int16_t scan[256];
    unsigned maximum = 0;
    uint64_t sum = 0;
    uint32_t remaining = bytes;
    while (remaining) {
        size_t n = remaining < sizeof(scan) ? remaining : sizeof(scan);
        if (fread(scan, 1, n, file) != n) break;
        for (size_t i = 0; i < n / sizeof(scan[0]); ++i) {
            int sample = scan[i];
            unsigned magnitude = abs(sample);
            if (magnitude > maximum) maximum = magnitude;
            sum += (uint32_t)(sample * sample);
        }
        remaining -= n;
    }
    if (fseek(file, start, SEEK_SET) || remaining) return false;
    *peak = maximum;
    *rms = (unsigned)(sqrt((double)sum / (bytes / sizeof(scan[0]))) + 0.5);
    return true;
}

bool memos_measure_file(FILE *file, uint32_t *duration_ms, unsigned *peak, unsigned *rms)
{
    if (!file || !duration_ms || fseek(file, 0, SEEK_SET) != 0) return false;
    memo_wav_t h;
    if (fread(&h, sizeof(h), 1, file) != 1 || !memo_wav_valid(h) ||
        !memos_pcm_levels(file, h.bytes, peak, rms)) return false;
    *duration_ms = (uint32_t)((uint64_t)h.bytes * 1000 / (2*RATE));
    return true;
}

static bool note_size(FILE *file, bool sd, uint32_t *bytes)
{
    if (sd) return memo_archive_read_header(file, bytes) && *bytes != 0;
    memo_wav_t header;
    if (fread(&header, sizeof(header), 1, file) != 1 || !memo_wav_valid(header) ||
        header.bytes == 0 || header.bytes > MEMO_INTERNAL_BYTES || (header.bytes & 1)) return false;
    *bytes = header.bytes;
    return true;
}

static void amplify_voice(int16_t *pcm, size_t count, float gain)
{
    if (gain <= 1.0f) return;
    for (size_t i = 0; i < count; ++i) {
        float magnitude = abs((int)pcm[i]) * gain;
        if (magnitude > 24000.0f) {
            float over = magnitude - 24000.0f;
            magnitude = 24000.0f + 8000.0f * over / (8000.0f + over);
        }
        pcm[i] = (int16_t)(pcm[i] < 0 ? -magnitude : magnitude);
    }
}

static const char *play_note(const char *directory, int number, bool sd)
{
    if (number <= 0) return N_("No recordings yet");
    if (stopped()) return N_("Playback stopped");
    char path[96];
    note_path(path, sizeof(path), directory, number);
    FILE *file = fopen(path, "rb");
    if (!file) return N_("Cannot open note");
    uint32_t bytes;
    if (!note_size(file, sd, &bytes)) {
        fclose(file);
        return N_("Unsupported or damaged note");
    }
    unsigned peak, rms;
    uint32_t probe_bytes = sd && bytes > 2 * RATE ? 2 * RATE : bytes;
    if (!memos_pcm_levels(file, probe_bytes, &peak, &rms)) { fclose(file); return N_("Cannot read note audio"); }
    if (peak < 4 && probe_bytes == bytes) { fclose(file); return N_("Recording is silent"); }
    if (stopped()) { fclose(file); return N_("Playback stopped"); }
    // Static gain keeps room noise steady during pauses. The soft knee preserves
    // headroom on occasional loud peaks without making normal speech pump.
    float gain = rms >= 10 ? fminf(12.0f, fmaxf(1.0f, 4000.0f / rms)) : 1.0f;
    play_pending_alarm();
    if (stopped()) { fclose(file); return N_("Playback stopped"); }
    bool opened = open_audio(false);
    if (!opened) { fclose(file); return N_("Speaker unavailable"); }
    if (!amp_ready) { close_speaker(false); fclose(file); return N_("Speaker clock/power unavailable"); }
    show_progress(N_("Play"), 0, bytes / (2*RATE), true);
    bool ok = true;
    uint32_t remaining = bytes;
    while (remaining && ok && !stopped()) {
        ok = pause_playback_for_alarm(&opened);
        if (!ok || stopped()) break;
        size_t n = remaining < sizeof(samples) ? remaining : sizeof(samples);
        if (fread(samples, 1, n, file) != n) { ok = false; break; }
        amplify_voice(samples, n / sizeof(samples[0]), gain);
        ok = write_mono(samples, n / sizeof(samples[0]));
        remaining -= n;
        if ((bytes - remaining) % (2*RATE) == 0)
            show_progress(N_("Play"), (bytes - remaining) / (2*RATE), bytes / (2*RATE), true);
    }
    if (opened) ok = close_speaker(ok && !stopped()) && ok;
    fclose(file);
    if (!ok) return N_("Playback interrupted");
    return stopped() ? N_("Playback stopped") : N_("Playback finished");
}

// Test before the first wear-levelling mount, since that mount may itself
// initialize metadata. A damaged or previously used volume is never reformatted.
static bool partition_is_blank(const esp_partition_t *part)
{
    uint32_t page[128];
    for (size_t offset = 0; offset < part->size; offset += sizeof(page)) {
        if (esp_partition_read(part, offset, page, sizeof(page)) != ESP_OK) return false;
        for (size_t i = 0; i < sizeof(page)/sizeof(page[0]); ++i) {
            if (page[i] != UINT32_MAX) return false;
        }
        if (offset % (128 * 1024) == 0) vTaskDelay(1);
    }
    return true;
}

static bool mount_internal(void)
{
    static wl_handle_t handle = WL_INVALID_HANDLE;
    if (handle != WL_INVALID_HANDLE) return true;
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "notes");
    if (!part) return false;
    esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = partition_is_blank(part), .max_files = 5,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
    };
    wl_handle_t mounted;
    if (esp_vfs_fat_spiflash_mount_rw_wl(INTERNAL_MOUNT, "notes", &cfg, &mounted) != ESP_OK) return false;
    handle = mounted;
    portENTER_CRITICAL(&guard);
    internal_ready = true;
    portEXIT_CRITICAL(&guard);
    return true;
}

static const char *run_note_action(unsigned commands, int steps, bool sd, uint32_t generation, bool *held)
{
    const char *directory = sd ? CARD_NOTE_DIR : NOTE_DIR;
    unsigned recovered_count = 0;
    if (sd) {
        memo_archive_state_t archive = memo_archive_open(directory, false);
        if (archive == MEMO_ARCHIVE_OCCUPIED) return N_("SD folder DAYMEMOS is already in use");
        if (archive == MEMO_ARCHIVE_IO) return N_("Cannot open SD note folder");
        if (archive == MEMO_ARCHIVE_READY && (commands & (SCAN | RECORD)) && !memo_archive_recover(directory, &recovered_count))
            return N_("Could not recover SD note");
    }
    catalog_t index;
    if (!scan_notes(directory, selected, &index)) return N_("Cannot read note directory");
    int last = index.last;
    bool recovered = sd || recover_pending(&last);
    if (!recovered && (commands & RECORD)) return N_("Check DAYLIGHT/PENDING.TMP");
    if (!index.found || index.last != last || (commands & LATEST)) {
        selected = last;
        if (!scan_notes(directory, selected, &index)) return N_("Cannot read note directory");
    }
    while (steps && index.count > 1) {
        if (steps > 0) {
            selected = index.next ? index.next : index.first;
            --steps;
        } else {
            selected = index.previous ? index.previous : index.last;
            ++steps;
        }
        if (!scan_notes(directory, selected, &index)) return N_("Cannot read note directory");
    }
    selected_rank = index.rank;
    note_count = index.count;
    if (commands & DELETE_NOTE) {
        portENTER_CRITICAL(&guard);
        int target = delete_target;
        portEXIT_CRITICAL(&guard);
        if (!target || target != selected) return N_("Selection changed");
        char path[96];
        note_path(path, sizeof(path), directory, target);
        if (sd) {
            uint32_t bytes;
            FILE *file = fopen(path, "rb");
            if (!file) return N_("Cannot open note");
            bool owned = note_size(file, true, &bytes);
            fclose(file);
            if (!owned) return N_("Unsupported or damaged note");
        }
        if (unlink(path) != 0) {
            if (errno == EIO) storage_write_failed = true;
            return N_("Note busy or unavailable");
        }
        selected = index.previous ? index.previous : index.next;
        if (scan_notes(directory, selected, &index)) {
            selected_rank = index.rank;
            note_count = index.count;
        } else {
            selected_rank = note_count = 0;
        }
        return N_("Note deleted");
    }
    if (commands & PLAY) return play_note(directory, selected, sd);
    if (commands & RECORD) {
        if (sd) {
            /* The writer takes its own card lock for the full recording. */
            sd_card_release();
            *held = false;
        }
        const char *result = sd ? record_card_note(generation, &last) : record_note(&last);
        if (last > index.last) {
            selected = last;
            selected_rank = ++note_count;
        }
        return result;
    }
    if (!recovered) return N_("Check DAYLIGHT/PENDING.TMP");
    if (recovered_count) return N_("Incomplete SD note recovered");
    if (!note_count) return N_("Ready to record");
    char path[96];
    note_path(path, sizeof(path), directory, selected);
    FILE *file = fopen(path, "rb");
    if (!file) return N_("Cannot open selected note");
    uint32_t bytes;
    bool valid = note_size(file, sd, &bytes);
    fclose(file);
    if (!valid) return N_("Unreadable WAV header");
    static char summary[42];
    unsigned seconds = (bytes / 2u + RATE - 1) / RATE;
    snprintf(summary,sizeof(summary),"N%07d.WAV / %u:%02u",selected,seconds/60,seconds%60);
    return summary;
}

static void service_storage(unsigned commands)
{
    sd_info_t card;
    sd_card_status(&card);
    portENTER_CRITICAL(&guard);
    int steps = browse_steps;
    browse_steps = 0;
    bool sd = selected_sd;
    uint32_t generation = (commands & (RECORD | PLAY | DELETE_NOTE)) ? action_generation : card.generation;
    portEXIT_CRITICAL(&guard);
    if (sd != shown_sd || (sd && catalog_generation != generation)) selected = steps = 0;
    shown_sd = sd;
    catalog_generation = sd ? generation : 0;
    note_count = selected_rank = 0;
    bool held = false;
    const char *result;
    if (!sd) result = mount_internal() ? run_note_action(commands, steps, false, 0, &held) : N_("Storage unavailable");
    else if (card.state != SD_MOUNTED) result = N_("Mount an SD card");
    else if (generation != card.generation || !(held = sd_card_acquire(generation, 1500)))
        result = N_("Card changed, removed or busy");
    else result = run_note_action(commands, steps, true, generation, &held);
    if (held) sd_card_release();
    publish(result, note_count > 0);
}

static void audio_task(void *arg)
{
    for (;;) {
        // Reservations and mailbox bits are published in the same critical
        // section. A delayed notification cannot put work behind the flush.
        xTaskNotifyWait(0, UINT32_MAX, NULL, portMAX_DELAY);
        portENTER_CRITICAL(&guard);
        unsigned commands = pending_commands;
        unsigned generation = shutdown_generation;
        pending_commands = 0;
        storage_working = (commands & (RECORD | PLAY | SCAN | BROWSE | DELETE_NOTE | LATEST)) != 0;
        portEXIT_CRITICAL(&guard);
        /* Finish an interrupted recording before the alarm uses its codec.
           Other queued work can wait while the alarm uses the idle speaker. */
        bool played_alarm = !(commands & RECORD) && play_pending_alarm();
        if (storage_working) {
            service_storage(commands);
            portENTER_CRITICAL(&guard);
            storage_working = false;
            portEXIT_CRITICAL(&guard);
        }
#if DAYLIGHT_STAGE >= 4
        if (commands & PROMPT) capture_prompt();
#endif
        if (commands & STREAM) {
            bool opened = !stopped() && open_audio(false);
            bool ok = opened && amp_ready;
            while (ok && !stopped()) {
                ok = pause_playback_for_alarm(&opened);
                if (!ok || stopped()) break;
                size_t n = stream_block(samples, BLOCK);
                if (n > BLOCK) { ok = false; break; }
                if (!n) break;
                ok = write_mono(samples, n);
            }
            if (opened) ok = close_speaker(ok && !stopped()) && ok;
            memset(samples, 0, sizeof(samples));
            stream_ended(ok);
            portENTER_CRITICAL(&guard);
            stream_block = NULL;
            state = MEMO_IDLE;
            portEXIT_CRITICAL(&guard);
        }
        if (commands & DELETE_NOTE) {
            portENTER_CRITICAL(&guard);
            delete_target = 0;
            portEXIT_CRITICAL(&guard);
        }
        if (commands & (RECORD | PLAY)) {
            portENTER_CRITICAL(&guard);
            state = MEMO_IDLE;
            visible_meter = (memo_meter_t){0};
            portEXIT_CRITICAL(&guard);
        }
        played_alarm = play_pending_alarm() || played_alarm;
        if (commands & (AUDIO_TEST | CHIME | SHORT)) {
            if (commands & AUDIO_TEST) test_audio_paths();
            else if (!played_alarm && (commands & CHIME)) completion_chime();
            else if (!played_alarm && short_sound()) atomic_fetch_add(&short_played, 1);
            portENTER_CRITICAL(&guard);
            short_audio_busy=(pending_commands & CHIME)!=0;
            bool follow=after_paw && !short_audio_busy && !played_alarm && shutdown_state==OPEN && !memo_alarm_busy(&daily_alarm);
            short_block=NULL;
            if(follow) {
                short_audio_busy=true;
                short_block=after_paw;
                short_request=after_request;
                pending_commands|=SHORT;
            }
            after_paw=NULL;
            portEXIT_CRITICAL(&guard);
            if(follow)xTaskNotify(worker,SHORT,eSetBits);
        }
        if (commands & FLUSH) {
            // All writable streams belong to this worker. Normal completion
            // fsyncs and closes the WAV, and FatFs syncs rename/unlink metadata.
            bool ok = !storage_write_failed;
            storage_write_failed = false;
            struct stat info;
            if (internal_ready && stat(PENDING_PATH, &info) == 0) {
                catalog_t index;
                if (!scan_notes(NOTE_DIR, 0, &index) || !recover_pending(&index.last)) ok = false;
            } else if (internal_ready && errno != ENOENT) ok = false;
            portENTER_CRITICAL(&guard);
            if (generation == shutdown_generation && shutdown_state == DRAINING)
                shutdown_state = ok ? DRAINED : FLUSH_FAILED;
            portEXIT_CRITICAL(&guard);
        }
    }
}

void memos_init(void)
{
    if (worker) return;
    if (!audio_buffers) audio_buffers = heap_caps_calloc(1, sizeof(*audio_buffers), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!audio_buffers) audio_buffers = calloc(1, sizeof(*audio_buffers));
    if (audio_buffers && xTaskCreate(audio_task, "voice-notes", 6144, NULL, 4, &worker) == pdPASS) {
        memos_rescan();
    } else {
        publish(N_("Audio worker unavailable"), false);
    }
}
