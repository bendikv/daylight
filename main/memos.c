#include "memos.h"
#include "lang.h"
#include "esp_heap_caps.h"
#include "settings.h"
#include "board.h"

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

#include "bsp/esp-bsp.h"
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
#include "freertos/task.h"

#define INTERNAL_MOUNT "/notes"
#define RESERVED_BYTES (32 * 1024u)

#define NOTE_DIR INTERNAL_MOUNT "/DAYLIGHT"
#define PENDING_PATH NOTE_DIR "/PENDING.TMP"
#define RATE 22050u
#define MAX_BYTES (60u * RATE * sizeof(int16_t))
#define LAST_NUMBER 9999999

enum { SCAN = 1, RECORD = 2, PLAY = 4, CHIME = 8, BROWSE = 16, DELETE_NOTE = 32, AUDIO_TEST = 64, FLUSH = 128, STREAM = 256, LATEST = 512, SHORT = 1024 };
static TaskHandle_t worker;
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static enum { OPEN, DRAINING, DRAINED, FLUSH_FAILED } shutdown_state;
static unsigned pending_commands, shutdown_generation;
static bool storage_write_failed; // Worker-owned until the next shutdown attempt.
static int output_gain = 32768;
static size_t (*stream_block)(int16_t *, size_t);
static void (*stream_ended)(bool);
static memo_state_t state = MEMO_IDLE;
static char message[64] = "Checking storage";
static char visible_detail[96] = N_("Checking storage");
static bool has_note, stop_requested, internal_ready, short_audio_busy;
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
static int pll_status, class_d_status, pll_source;
static bool amp_ready;

typedef struct {
    char riff[4]; uint32_t riff_size;
    char wave_fmt[8]; uint32_t fmt_size;
    uint16_t encoding, channels; uint32_t rate, byte_rate;
    uint16_t alignment, bits;
    char data[4]; uint32_t bytes;
} wav_header_t;

_Static_assert(sizeof(wav_header_t) == 44, "PCM WAV header");

static wav_header_t header_for(uint32_t bytes)
{
    return (wav_header_t){
        .riff = "RIFF", .riff_size = 36 + bytes, .wave_fmt = "WAVEfmt ",
        .fmt_size = 16, .encoding = 1, .channels = 1,
        .rate = RATE, .byte_rate = 2 * RATE, .alignment = 2, .bits = 16,
        .data = "data", .bytes = bytes,
    };
}

static bool is_our_format(wav_header_t header)
{
    wav_header_t expected = header_for(header.bytes);
    return memcmp(&header, &expected, sizeof(header)) == 0;
}

/* text is English and goes to the status the USB port reports; shown is what
   the Notes page says, in the language of the screen (NULL: text, translated). */
static void publish_shown(const char *text, const char *shown, bool available)
{
    char next[sizeof(message)] = {0};
    if (available && note_count)
        snprintf(next, sizeof(next), "Internal %d/%d  /  %s", selected_rank, note_count, text);
    else snprintf(next, sizeof(next), "Internal  /  %s", text);
    char detail[sizeof(visible_detail)] = {0};
    snprintf(detail, sizeof(detail), "%s", shown ? shown : tr(text));
    portENTER_CRITICAL(&guard);
    memcpy(visible_detail, detail, sizeof(visible_detail));
    memcpy(message, next, sizeof(message));
    has_note = available;
    visible_selection = available ? selected : 0;
    visible_rank = available ? selected_rank : 0;
    visible_count = available ? note_count : 0;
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
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !short_audio_busy;
    if (accepted) {
        pending_commands |= cmd;
        state = next;
        stop_requested = false;
        strcpy(message, N_("Opening storage"));
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, cmd, eSetBits);
}

void memos_record(void) { request_audio(RECORD, MEMO_RECORDING); }
void memos_play(void) { request_audio(PLAY, MEMO_PLAYING); }
bool memos_stream_start(size_t (*block)(int16_t *, size_t), void (*ended)(bool))
{
    if (!worker || !block || !ended) return false;
    portENTER_CRITICAL(&guard);
    bool ok = shutdown_state == OPEN && state == MEMO_IDLE && !short_audio_busy && !delete_target;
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
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && visible_selection != 0 &&
                    !delete_target && !short_audio_busy;
    if (accepted) {
        delete_target = visible_selection;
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

static bool request_short_audio(unsigned command)
{
    if (!worker) return false;
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !short_audio_busy;
    if (accepted) {
        short_audio_busy = true;
        pending_commands |= command;
    }
    portEXIT_CRITICAL(&guard);
    if (accepted) xTaskNotify(worker, command, eSetBits);
    return accepted;
}

void memos_chime(void) { request_short_audio(CHIME); }

static size_t (*short_block)(int16_t *, size_t, bool, int);
static int short_request;
static atomic_uint short_played;
unsigned memos_short_sounds(void) { return atomic_load(&short_played); }
bool memos_short_sound(size_t (*block)(int16_t *, size_t, bool, int), int request)
{
    if (!worker || !block) return false;
    portENTER_CRITICAL(&guard);
    bool accepted = shutdown_state == OPEN && state == MEMO_IDLE && !delete_target && !short_audio_busy;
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
    portENTER_CRITICAL(&guard);
    view->memo_state = state;
    view->has_memo = has_note;
    view->memo_index = visible_rank;
    view->memo_count = visible_count;
    memcpy(view->memo_status, message, sizeof(view->memo_status));
    memcpy(view->memo_detail, visible_detail, sizeof(view->memo_detail));
    portEXIT_CRITICAL(&guard);
}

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

/* Pin 0 carries the audio clock. The board's green light is taken to follow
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
    // CoreS3 drives WCK/BCK/DOUT from I²S1 TX. I²S0 only observes the pad
    // clocks in slave mode when a recording or the explicit test needs input.
    if (!tx_chan && !enable_audio_power()) return false;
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
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK) return NULL;
    audio_codec_i2c_cfg_t i2c = {.port=BSP_I2C_NUM, .bus_handle=bus,
        .addr=recording ? ES7210_CODEC_DEFAULT_ADDR : AW88298_CODEC_DEFAULT_ADDR};
    const audio_codec_ctrl_if_t *control = audio_codec_new_i2c_ctrl(&i2c);
    if (!control) return NULL;
    const audio_codec_if_t *codec;
    if (recording) {
        es7210_codec_cfg_t config = {.ctrl_if=control, .mic_selected=ES7210_SEL_MIC1|ES7210_SEL_MIC2};
        codec = es7210_codec_new(&config);
    } else {
        aw88298_codec_cfg_t config = {.ctrl_if=control, .reset_pin=-1};
        codec = aw88298_codec_new(&config);
    }
    if (!codec) audio_codec_delete_ctrl_if(control);
    return codec;
}

static int read_codec_reg(const audio_codec_if_t *codec, int reg)
{
    int value;
    return codec && codec->get_reg(codec, reg, &value) == ESP_CODEC_DEV_OK ? value : -1;
}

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

static bool close_path(bool recording)
{
    const audio_codec_if_t *codec = recording ? mic : speaker;
    bool ok = codec && (recording ? codec->enable(codec, false) == ESP_CODEC_DEV_OK :
                                    codec->mute(codec, true) == ESP_CODEC_DEV_OK &&
                                    codec->set_reg(codec, 0x04, 0x4003) == ESP_CODEC_DEV_OK);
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

static bool read_mic(void)
{
    size_t read = 0;
    if (i2s_channel_read(rx_chan, stereo_in, sizeof(stereo_in), &read, 300) != ESP_OK ||
        read != sizeof(stereo_in)) return false;
    for (int i = 0; i < BLOCK; ++i) {
        int frame = i * BUS_BLOCK / BLOCK;
        samples[i] = ((int)stereo_in[2*frame] + stereo_in[2*frame+2]) / 2;
        right_mic[i] = ((int)stereo_in[2*frame+1] + stereo_in[2*frame+3]) / 2;
    }
    return true;
}

static bool write_mono(const int16_t *input, size_t count)
{
    // Perceptual volume affects only memo playback and the local alarm chime.
    // The diagnostic waveform goes directly to write_frames at its reference level.
    portENTER_CRITICAL(&guard);
    int gain = output_gain;
    portEXIT_CRITICAL(&guard);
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

static bool completion_chime(void)
{
    if (!open_audio(false)) return false;
    if (!amp_ready) { close_speaker(false); return false; }
    bool ok = true;
    for (int block = 0; block < 12 && ok; ++block) {
        float hz = block < 6 ? 660.0f : 880.0f;
        for (int i = 0; i < BLOCK; ++i) {
            int j = (block % 6) * BLOCK + i;
            float envelope = fminf(1.0f, fminf(j, 6*BLOCK - 1-j) / BLOCK);
            samples[i] = (int16_t)(6000.0f * envelope * sinf(j * hz * 6.2831853f / RATE));
        }
        ok = write_mono(samples, BLOCK);
    }
    return close_speaker(ok) && ok;
}

/* A sound of a few seconds at most, made block by block by whoever asked. */
static bool short_sound(void)
{
    portENTER_CRITICAL(&guard);
    size_t (*block)(int16_t *, size_t, bool, int) = short_block;
    int request = short_request;
    portEXIT_CRITICAL(&guard);
    if (!block || !open_audio(false)) return false;
    if (!amp_ready) { close_speaker(false); return false; }
    bool ok = true;
    size_t made = block(samples, BLOCK, true, request);
    for (int blocks = 0; made && ok && blocks < 250; ++blocks) {
        if (made < BLOCK) memset(samples + made, 0, (BLOCK - made) * sizeof(samples[0]));
        ok = write_mono(samples, BLOCK);
        made = made < BLOCK ? 0 : block(samples, BLOCK, false, request);
    }
    return close_speaker(ok) && ok;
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
    int chip_id = read_codec_reg(speaker, 0), amp_vol = read_codec_reg(speaker, 0x0c);
    int control = read_codec_reg(speaker, 0x04), format = read_codec_reg(speaker, 0x06);
    int vbat = -1, pvdd = -1;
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
                vbat = read_codec_reg(speaker, 0x12);
                pvdd = read_codec_reg(speaker, 0x14);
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
    printf("DL AUDIO mic=%s peak=%d speaker=%s acoustic=%s mic_lane=%d ambient=%.0f,%.0f tones=%.0f,%.0f "
           "off=%.0f,%.0f right=%.0f,%.0f chip=%04x ctrl=%04x fmt=%04x vol=%04x vbat=%x pvdd=%x "
           "solo=%04x live=%04x,%04x,%04x pll=%04x,%d switch=%04x clock_hz=%u,%u,%u tx_bytes=%u rx_bytes=%u mclk_hz=%u\n",
           rx?"ok":"failed", peak, tx && amp_ready?"ok":"failed", acoustic?"ok":"failed", lane+1,
           bins[lane][0][0], bins[lane][0][1], bins[lane][1][0], bins[lane][2][1],
           bins[lane][2][0], bins[lane][1][1], bins[1][1][0], bins[1][2][1], chip_id,
           control, format, amp_vol, vbat, pvdd, solo, status[0], status[1], status[2], pll_status, pll_source, class_d_status, edges[0], edges[1], edges[2],
           sent_blocks*(unsigned)sizeof(stereo_out), captured_blocks*(unsigned)sizeof(stereo_in), edges[3]);
    fflush(stdout);
}

static void note_path(char *path, size_t capacity, int number)
{
    snprintf(path, capacity, NOTE_DIR "/N%07d.WAV", number);
}

typedef struct {
    int first, last, previous, next, count, rank;
    bool found;
} catalog_t;

static bool scan_notes(int selected, catalog_t *index)
{
    *index = (catalog_t){0};
    DIR *dir = opendir(NOTE_DIR);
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
    if (high < 0 || high >= LAST_NUMBER) return 0;
    ++high;
    /* The number must be on the flash before a file takes it. */
    return settings_set_int("daylight_memos", "highest", high) && settings_flush() ? high : 0;
}

static bool finish_file(FILE *file, uint32_t bytes, int *latest)
{
    wav_header_t header = header_for(bytes);
    bool ok = fseek(file, 0, SEEK_SET) == 0 &&
              fwrite(&header, sizeof(header), 1, file) == 1 && sync_stream(file);
    if (fclose(file) != 0 || !ok) return false;
    char path[96];
    int number = reserve_number(*latest);
    if (!number) return false;
    note_path(path, sizeof(path), number);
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
    wav_header_t header;
    struct stat info;
    if (stat(PENDING_PATH, &info) != 0) { fclose(file); return false; }
    if (info.st_size <= sizeof(header)) {
        fclose(file);
        return unlink(PENDING_PATH) == 0;
    }
    uint32_t bytes = info.st_size - sizeof(header);
    if (info.st_size > sizeof(header) + MAX_BYTES || fread(&header, sizeof(header), 1, file) != 1 ||
        !is_our_format(header)) {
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
    if (*latest >= LAST_NUMBER) return N_("Note directory is full");
    if (mkdir(NOTE_DIR, 0777) != 0 && errno != EEXIST) return N_("Cannot create note directory");
    if (stopped()) return N_("Recording canceled");
    uint64_t total, free_bytes;
    if (esp_vfs_fat_info(INTERNAL_MOUNT, &total, &free_bytes) != ESP_OK) return N_("Cannot check free space");
    if (free_bytes < RESERVED_BYTES + sizeof(samples)) return N_("Storage full");
    uint32_t limit = free_bytes - RESERVED_BYTES < MAX_BYTES ? free_bytes - RESERVED_BYTES : MAX_BYTES;
    limit -= limit % sizeof(samples);
    if (!open_audio(true)) return N_("Microphone unavailable");
    wav_header_t header = header_for(0);
    FILE *file = fopen(PENDING_PATH, "wb");
    bool ok = file && fwrite(&header, sizeof(header), 1, file) == 1;
    if (file && !ok) storage_write_failed = true;
    uint32_t bytes = 0;
    unsigned blocks = 0;
    show_progress(N_("Rec"), 0, limit / (2*RATE), *latest > 0);
    while (ok && !stopped() && bytes < limit) {
        ok = read_mic();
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
    return bytes == limit && limit < MAX_BYTES ? N_("Note saved; storage nearly full") : N_("Note saved");
}

bool memos_pcm_levels(FILE *file, uint32_t bytes, unsigned *peak, unsigned *rms)
{
    if (!file || !peak || !rms || !bytes || bytes > MAX_BYTES || bytes % sizeof(int16_t)) return false;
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
    wav_header_t h;
    if (fread(&h, sizeof(h), 1, file) != 1 || !is_our_format(h) ||
        !memos_pcm_levels(file, h.bytes, peak, rms)) return false;
    *duration_ms = (uint32_t)((uint64_t)h.bytes * 1000 / (2*RATE));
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

static const char *play_note(int number)
{
    if (number <= 0) return N_("No recordings yet");
    if (stopped()) return N_("Playback stopped");
    char path[96];
    note_path(path, sizeof(path), number);
    FILE *file = fopen(path, "rb");
    if (!file) return N_("Cannot open note");
    wav_header_t h;
    if (fread(&h, sizeof(h), 1, file) != 1 || !is_our_format(h) ||
        h.bytes == 0 || h.bytes > MAX_BYTES || (h.bytes & 1)) {
        fclose(file);
        return N_("Unsupported or damaged note");
    }
    unsigned peak, rms;
    if (!memos_pcm_levels(file, h.bytes, &peak, &rms)) { fclose(file); return N_("Cannot read note audio"); }
    if (peak < 4) { fclose(file); return N_("Recording is silent"); }
    if (stopped()) { fclose(file); return N_("Playback stopped"); }
    // Static gain keeps room noise steady during pauses. The soft knee preserves
    // headroom on occasional loud peaks without making normal speech pump.
    float gain = rms >= 10 ? fminf(12.0f, fmaxf(1.0f, 4000.0f / rms)) : 1.0f;
    if (!open_audio(false)) { fclose(file); return N_("Speaker unavailable"); }
    if (!amp_ready) { close_speaker(false); fclose(file); return N_("Speaker clock/power unavailable"); }
    show_progress(N_("Play"), 0, h.bytes / (2*RATE), true);
    bool ok = true;
    uint32_t remaining = h.bytes;
    while (remaining && ok && !stopped()) {
        size_t n = remaining < sizeof(samples) ? remaining : sizeof(samples);
        if (fread(samples, 1, n, file) != n) { ok = false; break; }
        amplify_voice(samples, n / sizeof(samples[0]), gain);
        ok = write_mono(samples, n / sizeof(samples[0]));
        remaining -= n;
        if ((h.bytes - remaining) % (2*RATE) == 0)
            show_progress(N_("Play"), (h.bytes - remaining) / (2*RATE), h.bytes / (2*RATE), true);
    }
    ok = close_speaker(ok && !stopped()) && ok;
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

static const char *run_note_action(unsigned commands, int steps)
{
    catalog_t index;
    if (!scan_notes(selected, &index)) return N_("Cannot read note directory");
    int last = index.last;
    bool recovered = recover_pending(&last);
    if (!recovered && (commands & RECORD)) return N_("Check DAYLIGHT/PENDING.TMP");
    if (!index.found || index.last != last || (commands & LATEST)) {
        selected = last;
        if (!scan_notes(selected, &index)) return N_("Cannot read note directory");
    }
    while (steps && index.count > 1) {
        if (steps > 0) {
            selected = index.next ? index.next : index.first;
            --steps;
        } else {
            selected = index.previous ? index.previous : index.last;
            ++steps;
        }
        if (!scan_notes(selected, &index)) return N_("Cannot read note directory");
    }
    selected_rank = index.rank;
    note_count = index.count;
    if (commands & DELETE_NOTE) {
        portENTER_CRITICAL(&guard);
        int target = delete_target;
        portEXIT_CRITICAL(&guard);
        if (!target || target != selected) return N_("Selection changed");
        char path[96];
        note_path(path, sizeof(path), target);
        if (unlink(path) != 0) {
            if (errno == EIO) storage_write_failed = true;
            return N_("Note busy or unavailable");
        }
        selected = index.previous ? index.previous : index.next;
        if (scan_notes(selected, &index)) {
            selected_rank = index.rank;
            note_count = index.count;
        } else {
            selected_rank = note_count = 0;
        }
        return N_("Note deleted");
    }
    if (commands & PLAY) return play_note(selected);
    if (commands & RECORD) {
        const char *result = record_note(&last);
        if (last > index.last) {
            selected = last;
            selected_rank = ++note_count;
        }
        return result;
    }
    if (!recovered) return N_("Check DAYLIGHT/PENDING.TMP");
    if (!note_count) return N_("Ready to record");
    char path[96];
    note_path(path, sizeof(path), selected);
    FILE *file = fopen(path, "rb");
    if (!file) return N_("Cannot open selected note");
    wav_header_t header;
    bool valid = fread(&header, 1, sizeof(header), file) == sizeof(header) && is_our_format(header);
    fclose(file);
    if (!valid) return N_("Unreadable WAV header");
    static char summary[42];
    unsigned seconds = (header.bytes / 2u + RATE - 1) / RATE;
    snprintf(summary,sizeof(summary),"N%07d.WAV / %u:%02u",selected,seconds/60,seconds%60);
    return summary;
}

static void service_storage(unsigned commands)
{
    portENTER_CRITICAL(&guard);
    int steps = browse_steps;
    browse_steps = 0;
    portEXIT_CRITICAL(&guard);
    note_count = selected_rank = 0;
    // The BSP uses GPIO35 for both LCD D/C and SD MISO and cannot operate
    // them concurrently. Internal flash keeps capture independent of display traffic.
    const char *result = mount_internal() ? run_note_action(commands, steps) : N_("Storage unavailable");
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
        portEXIT_CRITICAL(&guard);
        if (commands & (RECORD | PLAY | SCAN | BROWSE | DELETE_NOTE | LATEST)) service_storage(commands);
        if (commands & STREAM) {
            bool opened = !stopped() && open_audio(false);
            bool ok = opened && amp_ready;
            while (ok && !stopped()) {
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
            portEXIT_CRITICAL(&guard);
        }
        if (commands & (AUDIO_TEST | CHIME | SHORT)) {
            if (commands & AUDIO_TEST) test_audio_paths();
            else if (commands & CHIME) completion_chime();
            else if (short_sound()) atomic_fetch_add(&short_played, 1);
            portENTER_CRITICAL(&guard);
            short_audio_busy = false;
            portEXIT_CRITICAL(&guard);
        }
        if (commands & FLUSH) {
            // All writable streams belong to this worker. Normal completion
            // fsyncs and closes the WAV, and FatFs syncs rename/unlink metadata.
            bool ok = !storage_write_failed;
            storage_write_failed = false;
            struct stat info;
            if (internal_ready && stat(PENDING_PATH, &info) == 0) {
                catalog_t index;
                if (!scan_notes(selected, &index) || !recover_pending(&index.last)) ok = false;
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
