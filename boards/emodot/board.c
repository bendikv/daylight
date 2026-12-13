// VIEWESMART EMO-Dot 1.8. The CoreS3 BSP is not linked on this target.
#include "board.h"
#include "emodot.h"
#include "echo_panel.h"
#include "round.h"
#include "arcade.h"
#include "ui.h"
#include "crashlog.h"
#include "core_touch.h"
#include "touch_input.h"
#include "sd_card.h"
#include "network_tools.h"
#include <stdatomic.h>
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "battery_window.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char tag[] = "emodot";
static SemaphoreHandle_t pins;
static i2c_master_bus_handle_t bus;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t calibration;
static battery_window_t gauge;
static atomic_int detached_mv;
int emodot_last_detached_mv(void) { return atomic_load(&detached_mv); }
static uint16_t *shadow, *dma;
static uint32_t ticks(void) { return esp_timer_get_time()/1000; }
void board_pin_lock(void) { xSemaphoreTake(pins, portMAX_DELAY); }
void board_pin_unlock(void) { xSemaphoreGive(pins); }
bool board_display_lock(uint32_t ms) { return lvgl_port_lock(ms); }
void board_display_unlock(void) { lvgl_port_unlock(); }
i2c_master_bus_handle_t emodot_i2c(void) { return bus; }
bool board_is_cores3se(void) { return false; }
int board_panel_id(void) { return 0x77916; }
unsigned board_detect_peripherals(void) { return 0; }
int board_pmic_register(uint8_t addr) { (void)addr; return -1; }
void board_pin0_probe(char *out, size_t n) { snprintf(out, n, "BOOT button"); }
void board_set_brightness(int percent) { echo_panel_brightness(percent); }
bool board_power_off(void) { return false; } // physical switch
void board_display_power(bool on)
{
    if (board_display_lock(0)) {
        echo_panel_power(on);
        board_display_unlock();
    }
}

// Update only the affected rectangle. The shadow lives in external RAM. One
// internal strip is reused after each completed DMA transaction.
enum { ROWS = 16 };
static round_wallpaper_t wallpaper;
static int highlight_key;
static esp_err_t paint(int x, int y, int w, int h, bool page, int pressed)
{
    for (int row = 0; row < h; row += ROWS) {
        int lines = h-row < ROWS ? h-row : ROWS;
        uint16_t *out = dma;
        for (int j = y+row; j < y+row+lines; ++j) {
            for (int i = x; i < x+w; ++i) {
                uint16_t c = page ? round_pixel(shadow, i-VIEW_X, j-VIEW_Y) : round_frame(i, j, pressed, &wallpaper);
                *out++ = __builtin_bswap16(c);
            }
        }
        ESP_RETURN_ON_ERROR(echo_panel_draw(x, y+row, w, lines, dma), tag, "paint");
    }
    return ESP_OK;
}

static void move_sky_edge(int from, int to)
{
    if (from < to) paint(from, 0, to-from, VIEW_Y, false, highlight_key);
    if (from > to) paint(to, 0, from-to, VIEW_Y, false, highlight_key);
}

static void refresh_rim(void)
{
    round_wallpaper_t next = ui_round_wallpaper();
    round_wallpaper_t before = wallpaper;
    bool sliding = before.cells == next.cells && before.palette == next.palette;
    if (sliding && before.shift == next.shift) return;
    wallpaper = next;
    // Clouds over the fixed header stay in place. Send only the strip the
    // swipe uncovered. The mountains in the side margins move with the page.
    if (sliding) {
        move_sky_edge(sky_start(before.shift), sky_start(next.shift));
        move_sky_edge(sky_end(before.shift), sky_end(next.shift));
    } else paint(0, 0, FACE, VIEW_Y, false, highlight_key);
    if (!sliding || before.shift <= 0 || next.shift <= 0)
        paint(0, VIEW_Y, VIEW_X, SCENERY_H - VIEW_Y, false, OUTSIDE);
    if (!sliding || before.shift >= 0 || next.shift >= 0)
        paint(VIEW_X + VIEW_W, VIEW_Y, VIEW_X, SCENERY_H - VIEW_Y, false, OUTSIDE);
}

// A fidget spans the glass, including the areas normally used by the rim.
// Reuse the existing DMA staging buffer, with no additional display driver.
static esp_err_t paint_game(const uint16_t *frame)
{
    for (int y=0; y<FACE; y+=ROWS) {
        int lines=FACE-y < ROWS ? FACE-y : ROWS;
        for (int i=0; i<lines*FACE; ++i) dma[i]=__builtin_bswap16(frame[y*FACE+i]);
        ESP_RETURN_ON_ERROR(echo_panel_draw(0,y,FACE,lines,dma),tag,"game");
    }
    return ESP_OK;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    static bool native;
    const uint16_t *frame=arcade_round_frame();
    if (frame) {
        if (lv_display_flush_is_last(display)) {
            paint_game(frame);
            native=true;
        }
        lv_display_flush_ready(display);
        return;
    }
    int w = lv_area_get_width(area);
    uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
    for (int y = area->y1; y <= area->y2; ++y, data += stride)
        memcpy(shadow + y*PAGE_W + area->x1, data, w*2);
    int x = area->x1*9/10, y = area->y1*9/10;
    int right = ((area->x2+1)*9+9)/10, bottom = ((area->y2+1)*9+9)/10;
    paint(VIEW_X+x, VIEW_Y+y, right-x, bottom-y, true, OUTSIDE);
    if (lv_display_flush_is_last(display)) {
        if (native) {
            // Restore the shell in a single transition, even if the previous
            // and current rim have the same (plain) palette.
            native=false;
            wallpaper=ui_round_wallpaper();
            paint(0,0,FACE,VIEW_Y,false,highlight_key);
            paint(0,VIEW_Y,VIEW_X,VIEW_H,false,OUTSIDE);
            paint(VIEW_X+VIEW_W,VIEW_Y,VIEW_X,VIEW_H,false,OUTSIDE);
            paint(0,VIEW_Y+VIEW_H,FACE,FACE-VIEW_Y-VIEW_H,false,highlight_key);
        } else refresh_rim();
    }
    lv_display_flush_ready(display);
}

static struct {
    lv_point_t last;
    int owner, x, y;
    bool held, native;
    bezel_t key;
    const lv_point_t *injected;
    unsigned count;
} input;

static void highlight(int key, bool on)
{
    int pressed = on ? key : OUTSIDE;
    highlight_key = pressed;
    if (key == CONTROLS) paint(98, 10, 164, 56, false, pressed);
    if (key >= BACK && key <= SWITCH)
        paint(KEY_LEFT + (key-BACK)*KEY_STEP, KEY_Y-KEY_RADIUS, KEY_STEP, KEY_RADIUS*2, false, pressed);
}

static void read_touch(lv_indev_t *pointer, lv_indev_data_t *data)
{
    (void)pointer;
    data->state = LV_INDEV_STATE_RELEASED;
    data->point = input.last;
    if (input.injected) {
        ui_touch_note_contacts(input.injected, input.count);
        if (input.count == 1) {
            data->point = input.injected[0];
            data->state = LV_INDEV_STATE_PRESSED;
        }
        return;
    }
    int x = 0, y = 0;
    int state = echo_panel_touch(&x, &y, &data->continue_reading);
    if (state == PANEL_PENDING) {
        ui_touch_note_contacts(NULL, 1);
        return;
    }
    if (state == PANEL_BAD) {
        if (input.owner == PAGE) {
            arcade_cancel();
            ui_cancel_touch();
            lv_indev_wait_release(pointer);
        }
        highlight(input.owner, false);
        input.owner = OUTSIDE;
        input.held = true;
        ui_touch_note_bezel(false, bezel_cancel(&input.key));
        ui_touch_note_contacts(NULL, UI_TOUCH_CONTACTS_INVALID);
        return;
    }
    bool down = state == PANEL_DOWN;
    ui_touch_note_contacts(NULL, down ? 1 : 0);
    if (!down && !input.held) return;
    if (down && !input.held) {
        input.held = true;
        input.native = arcade_round_frame()!=NULL;
        input.owner = input.native ? PAGE : round_hit(x, y);
        input.x = x;
        input.y = y;
        if (input.owner >= BACK && input.owner <= SWITCH)
            bezel_begin(&input.key, 0, 53 + 106*(input.owner-BACK), 264, ticks());
        highlight(input.owner, true);
    }
    if (input.owner == PAGE && down) {
        // Keep drags attached to the page even across the lower navigation arc.
        data->point = input.last = input.native ?
            (lv_point_t){(x*319+179)/359,(y*239+179)/359} : (lv_point_t){
            page_coordinate(x - VIEW_X, PAGE_W), page_coordinate(y - VIEW_Y, PAGE_H)};
        data->state = LV_INDEV_STATE_PRESSED;
    } else if (input.owner >= BACK) {
        int dx = x-input.x, dy = y-input.y;
        if (down && (round_hit(x,y) != input.owner || dx*dx+dy*dy > 20*20)) {
            highlight(input.owner, false);
            ui_touch_note_bezel(false, bezel_cancel(&input.key));
            input.owner = OUTSIDE;
        } else {
            bezel_action_t action = input.owner == CONTROLS ? (down ? BEZEL_NONE : BEZEL_CONTROLS)
                : down ? bezel_hold(&input.key, ticks()) : bezel_release(&input.key);
            ui_touch_note_bezel(down, action);
            if (!down) highlight(input.owner, false);
        }
    }
    if (!down) {
        input.held = false;
        input.owner = OUTSIDE;
    }
}

// Logical test reports only. The physical controller has one contact.
void daylight_check_touch_contacts(lv_indev_t *p, const lv_point_t points[2], unsigned count)
{
    input.injected = points;
    input.count = count;
    lv_indev_read(p);
    input.injected = NULL;
}

esp_err_t board_init(void)
{
    // Mute the speaker before starting the display or configuring audio.
    const gpio_config_t pa = {.pin_bit_mask = 1ULL << EMODOT_PA_EN, .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_set_level(EMODOT_PA_EN, 0), tag, "mute");
    ESP_RETURN_ON_ERROR(gpio_config(&pa), tag, "amplifier");
    pins = xSemaphoreCreateMutex();
    shadow = heap_caps_calloc(PAGE_W*PAGE_H, 2, MALLOC_CAP_SPIRAM);
    dma = heap_caps_malloc(FACE*ROWS*2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    uint16_t *draw = heap_caps_malloc(PAGE_W*40*2, MALLOC_CAP_SPIRAM);
    if (!pins || !shadow || !dma || !draw) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR(echo_panel_init(&bus), tag, "panel");
    ESP_RETURN_ON_ERROR(paint(0,0,FACE,FACE,false,OUTSIDE), tag, "round frame");
    ESP_RETURN_ON_ERROR(sd_card_bus_init(), tag, "SD locks");
    if (!crashlog_safe_start()) sd_card_monitor_start();
    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    adc_oneshot_chan_cfg_t channel = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    if (adc_oneshot_new_unit(&unit, &adc) == ESP_OK &&
        adc_oneshot_config_channel(adc, ADC_CHANNEL_5, &channel) != ESP_OK) {
        adc_oneshot_del_unit(adc);
        adc = NULL;
    }
    if (adc) {
        const adc_cali_curve_fitting_config_t cal = {
            .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_5,
            .atten = channel.atten, .bitwidth = channel.bitwidth,
        };
        if (adc_cali_create_scheme_curve_fitting(&cal, &calibration) != ESP_OK)
            calibration = NULL;
    }
    lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
    cfg.task_affinity = 1;
    cfg.timer_period_ms = 3600000;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&cfg), tag, "LVGL");
    if (!board_display_lock(0)) return ESP_ERR_TIMEOUT;
    lv_tick_set_cb(ticks);
    lv_display_t *display = lv_display_create(PAGE_W, PAGE_H);
    if (display) {
        lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers(display, draw, NULL, PAGE_W*40*2, LV_DISPLAY_RENDER_MODE_PARTIAL);
        lv_display_set_flush_cb(display, flush);
    }
    lv_indev_t *pointer = display ? lv_indev_create() : NULL;
    if (pointer) {
        lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(pointer, display);
        lv_indev_set_read_cb(pointer, read_touch);
    }
    board_display_unlock();
    return pointer ? ESP_OK : ESP_ERR_NO_MEM;
}

static atomic_bool key_click;
static void key_edge(void *unused)
{
    (void)unused;
    static int64_t start;
    int64_t now = esp_timer_get_time();
    if (!gpio_get_level(GPIO_NUM_0)) start = now;
    else {
        if (start && now-start >= 25000) atomic_store(&key_click, true);
        start = 0;
    }
}

bool board_power_key_init(void)
{
    const gpio_config_t key = {.pin_bit_mask = 1ULL, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_ANYEDGE};
    return gpio_config(&key) == ESP_OK && gpio_isr_handler_add(GPIO_NUM_0, key_edge, NULL) == ESP_OK;
}
bool board_take_power_click(void) { return atomic_exchange(&key_click, false); }

power_state_t board_get_power(void)
{
    bool usb = usb_serial_jtag_is_connected();
    power_state_t p = power_decode(-1,-1,-1,-1,-1,usb);
    if (usb) p.source = POWER_USB;
    int sum = 0, sample;
    for (int i = 0; i < 10; ++i) {
        if (!adc || adc_oneshot_read(adc, ADC_CHANNEL_5, &sample) != ESP_OK) return p;
        sum += sample;
    }
    // A burst rejects ADC noise but cannot remove the USB/load transient.
    // Average across ten separate seconds as well. The card is never used.
    static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
    uint32_t ms = ticks();
    portENTER_CRITICAL(&guard);
    int raw = battery_sample(&gauge, ms, (sum+5)/10, usb);
    bool settled = gauge.detached == 10;
    portEXIT_CRITICAL(&guard);
    if (raw >= 0) {
        p.present = BATTERY_PRESENT;
        p.gauge_raw = raw;
        p.battery_pct = battery_estimate(raw);
        int pin_mv;
        // VIEWESMART specifies a 100k/100k divider. The chip's calibration
        // covers only the pin, so the displayed pack voltage is approximate.
        if (calibration && adc_cali_raw_to_voltage(calibration,raw,&pin_mv)==ESP_OK) {
            p.battery_mv = pin_mv * 2;
            if (!usb && settled) atomic_store(&detached_mv,p.battery_mv);
        }
    }
    return p;
}

// No external BM8563. Keep local wall time separate from the UTC TLS clock.
// With no manual time, use the synced system clock in the owner's UTC+5 zone.
static int64_t anchor, set_at;
static portMUX_TYPE clock_guard = portMUX_INITIALIZER_UNLOCKED;
bool board_rtc_epoch(int64_t *epoch)
{
    portENTER_CRITICAL(&clock_guard);
    int64_t local = anchor, at = set_at;
    portEXIT_CRITICAL(&clock_guard);
    if (local) *epoch = local + (esp_timer_get_time()-at)/1000000;
    else {
        int64_t utc = time(NULL);
        if (utc < 1577836800) return false;
        *epoch = utc + 60*network_saved_zone();
    }
    return true;
}
bool board_set_rtc_epoch(int64_t epoch)
{
    if (epoch < 946684800 || epoch >= 4102444800LL) return false;
    portENTER_CRITICAL(&clock_guard);
    anchor = epoch;
    set_at = esp_timer_get_time();
    portEXIT_CRITICAL(&clock_guard);
    return true;
}
bool board_set_clock(int hour, int minute)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    int64_t now;
    if (!board_rtc_epoch(&now)) now = 946684800;
    return board_set_rtc_epoch((now/86400)*86400 + hour*3600 + minute*60);
}
bool board_get_clock(int *hour, int *minute, int *second)
{
    int64_t now;
    if (!board_rtc_epoch(&now)) return false;
    *hour = now/3600%24;
    *minute = now/60%60;
    *second = now%60;
    return true;
}
