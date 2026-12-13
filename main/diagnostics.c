#include "diagnostics.h"
#include "home_launcher.h"
#include "board.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "arcade.h"
#endif
#include "os_stage.h"
#include "ui.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDE = 320, TALL = 240 };

static struct {
    uint16_t *shadow; /* a copy of every strip flushed while a dump is armed */
    int64_t started;
    uint32_t frames, total_us, longest_us, strips;
    uint64_t pixels;
} diag;

static void on_flush(lv_event_t *event)
{
    const lv_area_t *area = lv_event_get_param(event);
    lv_display_t *display = lv_event_get_target(event);
    int w = lv_area_get_width(area), h = lv_area_get_height(area);
    ++diag.strips;
    diag.pixels += (uint64_t)w * h;
    if (!diag.shadow || area->x1 < 0 || area->y1 < 0 || area->x2 >= WIDE || area->y2 >= TALL) return;
    const lv_draw_buf_t *strip = lv_display_get_buf_active(display);
    if (!strip) return;
    uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_RGB565);
    for (int row = 0; row < h; ++row)
        memcpy(diag.shadow + (area->y1 + row) * WIDE + area->x1, strip->data + (size_t)row * stride, (size_t)w * 2);
}
static void on_refresh(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_REFR_START) { diag.started = esp_timer_get_time(); return; }
    uint32_t took = (uint32_t)(esp_timer_get_time() - diag.started);
    ++diag.frames;
    diag.total_us += took;
    if (took > diag.longest_us) diag.longest_us = took;
}
void diagnostics_init(void)
{
    lv_display_t *display = lv_display_get_default();
    lv_display_add_event_cb(display, on_flush, LV_EVENT_FLUSH_START, NULL);
    lv_display_add_event_cb(display, on_refresh, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(display, on_refresh, LV_EVENT_REFR_READY, NULL);
}

/* Runs of equal pixels as count, low byte, high byte: a pixel UI is mostly runs. */
static void send_screen(void)
{
    if (!board_display_lock(3000)) { puts("DL ERR display busy"); return; }
    int w = WIDE, h = TALL;
#ifdef CONFIG_DAYLIGHT_EMODOT
    const uint16_t *native = arcade_round_frame();
    if (native) w = h = 360;
#endif
    uint16_t *pixels = heap_caps_calloc(w * h, sizeof(*pixels), MALLOC_CAP_SPIRAM);
    if (!pixels) { board_display_unlock(); puts("DL ERR no memory for the screen"); return; }
#ifdef CONFIG_DAYLIGHT_EMODOT
    // Native play bypasses the LVGL strips. Match the glass mask in the simulator.
    if (native) {
        for (int y = 0; y < h; ++y) {
            int dy = 2*y - (h-1);
            for (int x = 0; x < w; ++x) {
                int dx = 2*x - (w-1);
                if (dx*dx + dy*dy <= w*w) pixels[y*w+x] = native[y*w+x];
            }
        }
    } else
#endif
    {
        diag.shadow = pixels;
        lv_obj_invalidate(lv_screen_active());
        lv_obj_invalidate(lv_layer_top());
        lv_refr_now(NULL);
        diag.shadow = NULL;
    }
    board_display_unlock();
    printf("DL SCREEN %d %d rle565\n", w, h);
    uint8_t raw[384], encoded[520];
    size_t used = 0, total = 0, out;
    uint32_t crc = 0;
    bool failed = false;
    for (int i = 0; i < w * h && !failed; ) {
        int run = 1;
        while (run < 255 && i + run < w * h && pixels[i + run] == pixels[i]) ++run;
        raw[used++] = (uint8_t)run;
        raw[used++] = (uint8_t)pixels[i];
        raw[used++] = (uint8_t)(pixels[i] >> 8);
        i += run;
        if (used == sizeof(raw) || i == w * h) {
            if (!usb_serial_jtag_is_connected() || mbedtls_base64_encode(encoded, sizeof(encoded), &out, raw, used)) failed = true;
            else printf("DL DATA %.*s\n", (int)out, encoded);
            crc = esp_rom_crc32_le(crc, raw, used);
            total += used;
            used = 0;
        }
    }
    free(pixels);
    if (failed) puts("DL ERR transfer interrupted");
    else printf("DL END %u %08lx\n", (unsigned)total, (unsigned long)crc);
}

static unsigned count(lv_obj_t *obj)
{
    unsigned total = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) total += count(lv_obj_get_child(obj, (int32_t)i));
    return total;
}
static void report(void)
{
    if (!board_display_lock(2000)) { puts("DL ERR display busy"); return; }
    uint32_t frames = diag.frames, total = diag.total_us, longest = diag.longest_us, strips = diag.strips;
    uint64_t pixels = diag.pixels;
    diag.frames = diag.total_us = diag.longest_us = diag.strips = 0;
    diag.pixels = 0;
    unsigned objects = count(lv_screen_active()) + count(lv_layer_top()) + count(lv_layer_sys());
    board_display_unlock();
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t psram = MALLOC_CAP_SPIRAM;
    printf("DL PERF frames=%lu mean_us=%lu longest_us=%lu strips=%lu pixels=%llu objects=%u "
           "internal_free=%u internal_least=%u internal_biggest=%u psram_free=%u "
           "psram_least=%u psram_biggest=%u dma_biggest=%u\n",
           (unsigned long)frames, (unsigned long)(frames ? total / frames : 0), (unsigned long)longest,
           (unsigned long)strips, (unsigned long long)pixels,
           objects,
           (unsigned)heap_caps_get_free_size(internal),
           (unsigned)heap_caps_get_minimum_free_size(internal),
           (unsigned)heap_caps_get_largest_free_block(internal),
           (unsigned)heap_caps_get_free_size(psram),
           (unsigned)heap_caps_get_minimum_free_size(psram),
           (unsigned)heap_caps_get_largest_free_block(psram),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
}

/* Redraws everything on screen and returns the time in microseconds. */
static uint32_t full_frame(void)
{
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    int64_t start = esp_timer_get_time();
    lv_refr_now(NULL);
    return (uint32_t)(esp_timer_get_time() - start);
}
static void bench(void)
{
    if (!board_display_lock(3000)) { puts("DL ERR display busy"); return; }
    uint32_t least = UINT32_MAX, most = 0, sum = 0;
    for (int i = 0; i < 8; ++i) {
        uint32_t took = full_frame();
        if (took < least) least = took;
        if (took > most) most = took;
        sum += took;
    }
    /* The same with one plain sheet over everything: what filling, swapping
       and sending the pixels cost when there is nothing to draw. */
    lv_obj_t *sheet = lv_obj_create(lv_screen_active()); /* on the screen, so LVGL starts drawing from it */
    uint32_t blank = 0;
    if (sheet) {
        lv_obj_remove_style_all(sheet);
        lv_obj_set_size(sheet, lv_display_get_horizontal_resolution(NULL), lv_display_get_vertical_resolution(NULL));
        lv_obj_set_style_bg_color(sheet, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
        full_frame();
        for (int i = 0; i < 4; ++i) blank += full_frame();
        lv_obj_delete(sheet);
        full_frame();
    }
    board_display_unlock();
    printf("DL PERF full_frame_us mean=%lu least=%lu most=%lu blank=%lu\n", (unsigned long)(sum / 8), (unsigned long)least,
           (unsigned long)most, (unsigned long)(blank / 4));
}
#if DAYLIGHT_STAGE >= 4
static uint32_t now_us(void) { return (uint32_t)esp_timer_get_time(); }
static void swipe(void)
{
    if (!board_display_lock(3000)) { puts("DL ERR display busy"); return; }
    /* From the first page to the second, then from the second to the third. */
    uint32_t mean[2] = {0}, worst[2] = {0};
    bool ok = ui_check_launch(1) && home_launcher_swipe_times(0, &mean[0], &worst[0], now_us);
    bool second = ok && home_launcher_swipe_times(1, &mean[1], &worst[1], now_us);
    if (ok) ui_check_launch(1);
    board_display_unlock();
    if (ok) printf("DL PERF swipe_frame_us mean=%lu worst=%lu next_mean=%lu next_worst=%lu\n", (unsigned long)mean[0],
                   (unsigned long)worst[0], (unsigned long)(second ? mean[1] : 0), (unsigned long)(second ? worst[1] : 0));
    else puts("DL ERR Home is not showing");
}
static void open_app(unsigned id, bool timed)
{
    if (!board_display_lock(3000)) { puts("DL ERR display busy"); return; }
    lv_refr_now(NULL);
    int64_t start = esp_timer_get_time();
    bool ok = ui_check_launch(id);
    lv_obj_update_layout(lv_screen_active());
    uint32_t built = (uint32_t)(esp_timer_get_time() - start);
    start = esp_timer_get_time();
    lv_refr_now(NULL);
    uint32_t painted = (uint32_t)(esp_timer_get_time() - start);
    board_display_unlock();
    if (!ok) printf("DL ERR app %u did not open\n", id);
    else if (timed) printf("DL PERF open=%u build_us=%lu paint_us=%lu\n", id, (unsigned long)built, (unsigned long)painted);
    else printf("DL OPEN ok %u\n", id);
}
#endif

bool diagnostics_command(const char *line)
{
    if (!strcmp(line, "screen")) send_screen();
    else if (!strcmp(line, "perf")) report();
    else if (!strcmp(line, "perf bench")) bench();
#if DAYLIGHT_STAGE >= 4
#ifdef CONFIG_DAYLIGHT_EMODOT
    else if (!strncmp(line,"visit ",6)) {
        char reply[192];
        if (!board_display_lock(3000)) { puts("DL ERR display busy"); return true; }
        bool ok=ui_check_visit(line+6,reply,sizeof(reply));
        board_display_unlock();
        if(ok) printf("DL VISIT %s\n",reply);
        else puts("DL ERR No matching cat visit control");
    }
    else if (!strncmp(line,"duel ",5)) {
        char reply[300];
        if (!board_display_lock(3000)) { puts("DL ERR display busy"); return true; }
        bool ok=ui_check_duel(line+5,reply,sizeof(reply));
        board_display_unlock();
        if(ok) printf("DL duel %s\n",reply);
        else puts("DL ERR no matching Versus screen or touch in progress");
    }
#endif
    else if (!strcmp(line, "perf swipe")) swipe();
    else if (!strncmp(line, "perf open ", 10)) open_app((unsigned)atoi(line + 10), true);
    else if (!strncmp(line, "open ", 5)) open_app((unsigned)atoi(line + 5), false);
#endif
    else return false;
    return true;
}
