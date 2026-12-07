#include "status_icons.h"
#include "kit.h"
#include "os_stage.h"
#if DAYLIGHT_STAGE >= 2
#include "wifi_service.h"
#endif
#if DAYLIGHT_STAGE >= 4
#include "ble_service.h"
#endif
#include <stdio.h>
#if defined(ESP_PLATFORM) && DAYLIGHT_STAGE >= 4
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

enum { INK = KIT_INK, OFF = KIT_LINE, IDLE = KIT_SKY, PAPER = KIT_PAPER, YELLOW = KIT_YELLOW };
/* The battery's cells are 2x2 pixels. */
enum { CELL = 2, PLUG_LEFT = 0, WIFI_LEFT = 16, BT_LEFT = 36, BATTERY_LEFT = 54, PLUG_WIDE = 10, WIFI_WIDE = 14, BT_WIDE = 10, BATTERY_WIDE = 20 };

/* The radio icons are drawn pixel for pixel with two-pixel strokes, so the
   arcs and the rune keep their shape. 2 and 1 are the outer and inner arcs of
   the Wi-Fi fan; o is its dot. */
static const char *const fan[] = {
    "...22222222...",
    ".222222222222.",
    "222........222",
    "..............",
    ".....1111.....",
    "...11111111...",
    "..111....111..",
    "..............",
    "..............",
    "......oo......",
    ".....oooo.....",
    "......oo......",
};
static const char *const rune[] = {
    "....XX....",
    "....XXX...",
    "....XXXX..",
    "XX..XX.XX.",
    ".XX.XX.XX.",
    "..XXXXXX..",
    "...XXXX...",
    "...XXXX...",
    "..XXXXXX..",
    ".XX.XX.XX.",
    "XX..XX.XX.",
    "....XXXX..",
    "....XXX...",
    "....XX....",
};
static const char *const cell[] = {
    "XXXXXXXXX.",
    "X.......X.",
    "X.......XX",
    "X.......XX",
    "X.......X.",
    "XXXXXXXXX.",
};
/* Two pins, a body and its cord: twelve pixels tall like Wi-Fi and the battery. */
static const char *const plug[] = {
    "..XX..XX..",
    "..XX..XX..",
    "..XX..XX..",
    "XXXXXXXXXX",
    "XXXXXXXXXX",
    "XX......XX",
    "XX......XX",
    ".XX....XX.",
    "..XXXXXX..",
    "....XX....",
    "....XX....",
    "....XX....",
};
/* The bolt is drawn pixel for pixel across the middle of the battery. */
static const char *const bolt[] = {
    "...XX.",
    "..XX..",
    ".XX...",
    "XXXXXX",
    "...XX.",
    "..XX..",
    ".XX...",
    "XX....",
};

static struct {
    lv_obj_t *shown;
    status_icons_t status;
    int battery;
    bool charging, narrow; /* narrow: the block on screen has no place for the plug */
    status_plug_t plug;
    int pretend_wifi, pretend_bluetooth;
} icons = {.battery = -1, .pretend_wifi = -1, .pretend_bluetooth = -1};

status_icons_t status_icons_read(void)
{
    status_icons_t now = {RADIO_WIFI_OFF, RADIO_BT_OFF, icons.battery, icons.charging, icons.plug};
#if DAYLIGHT_STAGE >= 2
    wf_state_t state;
    int8_t rssi;
    wf_glance(&state, &rssi);
    switch (state) {
    case WF_OFF: break;
    case WF_IDLE: now.wifi = RADIO_WIFI_IDLE; break;
    case WF_READY: now.wifi = rssi >= -60 ? RADIO_WIFI_STRONG : rssi >= -75 ? RADIO_WIFI_FAIR : RADIO_WIFI_WEAK; break;
    case WF_AP: now.wifi = RADIO_WIFI_HOTSPOT; break;
    default: now.wifi = RADIO_WIFI_BUSY; break;
    }
#endif
#if DAYLIGHT_STAGE >= 4
    switch (dl_ble_glance()) {
    case DL_BLE_OFF: break;
    case DL_BLE_READY: now.bluetooth = RADIO_BT_READY; break;
    case DL_BLE_CONNECTED: now.bluetooth = RADIO_BT_LINKED; break;
    default: now.bluetooth = RADIO_BT_BUSY; break;
    }
#endif
    if (icons.pretend_wifi >= 0) now.wifi = (radio_wifi_t)icons.pretend_wifi;
    if (icons.pretend_bluetooth >= 0) now.bluetooth = (radio_bt_t)icons.pretend_bluetooth;
    return now;
}
unsigned status_icons_app(void)
{
    return status_icons_read().bluetooth != RADIO_BT_OFF ? 73 : 71;
}
void status_icons_refresh(void)
{
    status_icons_t now = status_icons_read();
    if (now.wifi == icons.status.wifi && now.bluetooth == icons.status.bluetooth &&
        now.battery == icons.status.battery && now.charging == icons.status.charging && now.plug == icons.status.plug) return;
    icons.status = now;
    if (icons.shown) lv_obj_invalidate(icons.shown);
}
void status_icons_power(int percent, bool charging, status_plug_t plugged)
{
    icons.battery = percent > 100 ? 100 : percent;
    icons.charging = charging;
    icons.plug = plugged;
}
void status_icons_pretend(int wifi, int bluetooth)
{
    icons.pretend_wifi = wifi;
    icons.pretend_bluetooth = bluetooth;
    status_icons_refresh();
}

static int wifi_ink(radio_wifi_t look, char part)
{
    switch (look) {
    case RADIO_WIFI_OFF: return OFF;
    case RADIO_WIFI_IDLE: return IDLE;
    case RADIO_WIFI_BUSY: return part == 'o' ? YELLOW : IDLE;
    case RADIO_WIFI_HOTSPOT: return YELLOW;
    default: {
        /* Weak lights the dot, fair adds the inner arc and strong the outer. */
        int lit = look - RADIO_WIFI_WEAK;
        return part == 'o' || part - '0' <= lit ? PAPER : OFF;
    }
    }
}
static int bt_ink(radio_bt_t look)
{
    return look == RADIO_BT_OFF ? OFF : look == RADIO_BT_READY ? IDLE : look == RADIO_BT_BUSY ? YELLOW : PAPER;
}
static void block(lv_layer_t *layer, int x, int y, int w, int h, int color)
{
    static const lv_area_t screen = {0, 0, 0, 0};
    kit_fill(layer, &screen, x, y, w, h, color);
}
/* Draws the cells of a sprite that `wanted` names, in runs. */
static void sprite(lv_layer_t *layer, const char *const *rows, int count, int x, int y, int scale, char wanted, int color)
{
    for (int r = 0; r < count; ++r)
        for (int c = 0; rows[r][c]; ++c) {
            if (rows[r][c] != wanted) continue;
            int run = 1;
            while (rows[r][c + run] == wanted) ++run;
            block(layer, x + c * scale, y + r * scale, run * scale, scale, color);
            c += run - 1;
        }
}
static void draw(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(event), &a);
    const status_icons_t *s = &icons.status;
    /* Wi-Fi and the battery are twelve pixels tall and sit one pixel down, so
       all three share a centre line. */
    if (icons.narrow) a.x1 -= WIFI_LEFT; /* everything else keeps its distance from the right edge */
    else if (s->plug != PLUG_NONE) sprite(layer, plug, 12, a.x1 + PLUG_LEFT, a.y1 + 1, 1, 'X', s->plug == PLUG_COMPUTER ? PAPER : IDLE);
    for (const char *part = "21o"; *part; ++part)
        sprite(layer, fan, 12, a.x1 + WIFI_LEFT, a.y1 + 1, 1, *part, wifi_ink(s->wifi, *part));
    sprite(layer, rune, 14, a.x1 + BT_LEFT, a.y1, 1, 'X', bt_ink(s->bluetooth));
    int x = a.x1 + BATTERY_LEFT, y = a.y1 + 1;
    sprite(layer, cell, 6, x, y, CELL, 'X', s->battery < 0 ? OFF : PAPER);
    if (s->battery > 0) {
        int width = (s->battery * 12 + 50) / 100;
        block(layer, x + 3, y + 3, width ? width : 1, 6, s->battery <= 20 ? YELLOW : IDLE);
    }
    if (s->charging) {
        /* A dark edge keeps the bolt clear of the charge behind it. */
        sprite(layer, bolt, 8, x + 5, y + 2, 1, 'X', INK);
        sprite(layer, bolt, 8, x + 7, y + 2, 1, 'X', INK);
        sprite(layer, bolt, 8, x + 6, y + 2, 1, 'X', YELLOW);
    }
}
static void gone(lv_event_t *event)
{
    if (lv_event_get_target(event) == icons.shown) icons.shown = NULL;
}
lv_obj_t *status_icons_create(lv_obj_t *parent, int x, int y, bool with_plug)
{
    icons.narrow = !with_plug;
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, with_plug ? STATUS_ICONS_WIDE : STATUS_ICONS_NARROW, STATUS_ICONS_TALL);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, gone, LV_EVENT_DELETE, NULL);
    icons.shown = obj;
    icons.status = status_icons_read();
    return obj;
}
bool status_icons_places(lv_area_t *wifi, lv_area_t *bluetooth, lv_area_t *battery)
{
    if (!icons.shown) return false;
    lv_obj_update_layout(icons.shown);
    lv_area_t a;
    lv_obj_get_coords(icons.shown, &a);
    if (icons.narrow) a.x1 -= WIFI_LEFT;
    *wifi = (lv_area_t){a.x1 + WIFI_LEFT, a.y1 + 1, a.x1 + WIFI_LEFT + WIFI_WIDE - 1, a.y1 + 12};
    *bluetooth = (lv_area_t){a.x1 + BT_LEFT, a.y1, a.x1 + BT_LEFT + BT_WIDE - 1, a.y1 + 13};
    *battery = (lv_area_t){a.x1 + BATTERY_LEFT, a.y1 + 1, a.x1 + BATTERY_LEFT + BATTERY_WIDE - 1, a.y1 + 12};
    return true;
}
bool status_icons_plug_place(lv_area_t *where)
{
    if (!icons.shown || icons.narrow || icons.status.plug == PLUG_NONE) return false;
    lv_obj_update_layout(icons.shown);
    lv_area_t a;
    lv_obj_get_coords(icons.shown, &a);
    *where = (lv_area_t){a.x1 + PLUG_LEFT, a.y1 + 1, a.x1 + PLUG_LEFT + PLUG_WIDE - 1, a.y1 + 12};
    return true;
}

#if defined(ESP_PLATFORM) && DAYLIGHT_STAGE >= 4
/* Waits until the icons on screen have drawn a state. lit: any state but off. */
static bool drawn(bool wifi, int wanted, bool lit, int milliseconds)
{
    for (int waited = 0; waited <= milliseconds; waited += 100) {
        int now = wifi ? (int)icons.status.wifi : (int)icons.status.bluetooth;
        if (icons.shown && (lit ? now != 0 : now == wanted)) return true;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}
bool status_icons_devicecheck(char *message, size_t capacity)
{
    status_icons_t start = status_icons_read();
    if (start.wifi != RADIO_WIFI_OFF || start.bluetooth != RADIO_BT_OFF || dl_radio_owner() != DL_RADIO_FREE) {
        snprintf(message, capacity, "radio in use / turn Wi-Fi and Bluetooth off first");
        return false;
    }
    bool dark = drawn(true, RADIO_WIFI_OFF, false, 3000) && drawn(false, RADIO_BT_OFF, false, 500);
    dl_ble_request_t bluetooth = {.action = DL_BT_ON};
    bool ready = dark && dl_ble_submit(&bluetooth) && drawn(false, RADIO_BT_READY, false, 12000);
    bluetooth.action = DL_BT_ADVERTISE;
    bool visible = ready && dl_ble_submit(&bluetooth) && drawn(false, RADIO_BT_BUSY, false, 6000);
    bluetooth.action = DL_BT_OFF;
    bool off = dl_ble_submit(&bluetooth) && drawn(false, RADIO_BT_OFF, false, 12000);
    for (int waited = 0; waited < 6000 && dl_radio_owner() != DL_RADIO_FREE; waited += 100) vTaskDelay(pdMS_TO_TICKS(100));
    wf_request_t wifi = {.type = WF_ENABLE};
    bool wifi_on = off && wf_submit(&wifi) && drawn(true, 0, true, 12000);
    int wifi_look = (int)icons.status.wifi;
    wifi.type = WF_DISABLE;
    bool wifi_off = wf_submit(&wifi) && drawn(true, RADIO_WIFI_OFF, false, 12000);
    snprintf(message, capacity,
             "statusbar off=%d bt_ready=%d bt_visible=%d bt_off=%d wifi_on=%d wifi_look=%d wifi_off=%d battery=%d charging=%d plug=%d",
             dark, ready, visible, off, wifi_on, wifi_look, wifi_off, icons.status.battery, icons.status.charging, (int)icons.status.plug);
    return dark && ready && visible && off && wifi_on && wifi_off;
}
#else
bool status_icons_devicecheck(char *message, size_t capacity)
{
    snprintf(message, capacity, "The status line check needs the CoreS3");
    return false;
}
#endif
