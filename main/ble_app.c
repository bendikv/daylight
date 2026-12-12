#include "ble_app.h"
#include "lang.h"
#include "events.h"
#include "kit.h"
#include "apps.h"
#include "ble_service.h"
#include "pixel_font.h"
#include "touch_input.h"
#include "keyboard.h"
#include "wifi_service.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

typedef enum { MENU, NEARBY, DEVICE, VALUES, VALUE, PAIRING, PAIRED, BOND, PHONE, EDIT } page_t;
enum {
    BACK = 128,
    POWER,
    WIFI_OFF,
    WIFI_PAIRED,
    SCAN,
    STOP_SCAN,
    SHOW,
    HIDE,
    OPEN_LINK,
    DROP,
    PAIRED_LIST,
    PAIR,
    YES,
    NO,
    READ,
    WRITE,
    LIVE,
    SEND,
    BROWSE,
    CONNECT_BOND,
    FORGET,
    REALLY_FORGET,
    SELECT_NEAR = 200,
    SELECT_SERVICE = 220,
    SELECT_VALUE = 240,
    SELECT_BOND = 270
};
static struct {
    lv_obj_t *parent, *input;
    page_t page, resume, edit_from, connect_from;
    uint32_t link, asked; /* link 0: this page asked for a connection and is waiting for it */
    uint16_t value, service;
    char value_uuid[37], service_uuid[37];
    dl_ble_addr_t bond, named;
    char peer_name[32], feedback[64], broadcast_address[18], draft[BLE_VALUE_MAX + 1];
    bool sending, confirming, opening_paired;
} ui;
/* Keep the two screen snapshots in PSRAM while the app is open. */
static dl_ble_view_t *screen_views, *shown, *arriving;
static bool room(void)
{
    if (screen_views) return true;
#ifdef ESP_PLATFORM
    screen_views = heap_caps_calloc(2, sizeof(*screen_views), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (!screen_views) screen_views = calloc(2, sizeof(*screen_views));
    if (!screen_views) return false;
    shown = screen_views;
    arriving = screen_views + 1;
    return true;
}
static void paint(void);
static void press(lv_event_t *e);

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, int fill)
{
    return kit_box(p, x, y, w, h, fill);
}
static lv_obj_t *text(lv_obj_t *p, int x, int y, const char *s, bool small, int color)
{
    return kit_label(p, x, y, s, small ? KIT_SMALL : KIT_BODY, color);
}
static lv_obj_t *fitted(lv_obj_t *p, int x, int y, int width, const char *s, bool small, int color)
{
    return kit_fitted(p, x, y, width, s, small ? KIT_SMALL : KIT_BODY, color);
}
static void press(lv_event_t *e);
static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *s, int id, int fill, bool small)
{
    lv_obj_t *b = kit_button(p, x, y, w, h, s, fill, KIT_PAPER, press, (void *)(intptr_t)id);
    if (small) lv_obj_set_style_text_font(lv_obj_get_child(b, 0), KIT_SMALL, 0);
    return b;
}
static lv_obj_t *list(int top)
{
    return kit_scroll(ui.parent, 6, top, 308, 198 - top);
}
static void row(lv_obj_t *container, int index, const char *name, int id, bool primary)
{
    lv_obj_t *b = button(container, 0, index * 42, 302, 39, name, id, primary ? KIT_ROYAL : KIT_PANEL, false);
    lv_obj_align(lv_obj_get_child(b, 0), LV_ALIGN_LEFT_MID, 12, 0);
}
/* Two lines: what it is, then the detail someone needs to choose it. */
static lv_obj_t *entry(lv_obj_t *container, int index, const char *title, const char *detail, int id)
{
    lv_obj_t *b = button(container, 0, index * 45, 302, 41, "", id, KIT_PANEL, true);
    fitted(b, 9, 2, 285, title, false, KIT_PAPER);
    fitted(b, 9, 24, 285, detail, true, KIT_MUTED);
    return b;
}
static void note(const char *s)
{
    ui.broadcast_address[0] = 0;
    snprintf(ui.feedback, sizeof(ui.feedback), "%s", s);
}
static void route(page_t page)
{
    if (ui.page == EDIT && page != EDIT) memset(ui.draft, 0, sizeof(ui.draft));
    ui.page = page;
    note("");
    paint();
}
static void header(const char *title)
{
    fitted(ui.parent, 10, 7, 236, title, false, KIT_PAPER);
    button(ui.parent, 254, 0, 58, 29, tr("Back"), BACK, KIT_PANEL, true);
}
static void status_line(int y)
{
    fitted(ui.parent, 10, y, 300, ui.feedback[0] ? tr(ui.feedback) : tr(shown->notice), true, KIT_YELLOW);
}
static bool submit(const dl_ble_request_t *request)
{
    if (dl_ble_submit(request)) return true;
    note(N_("Busy / try again"));
    paint();
    return false;
}
static bool simple(dl_ble_action_t action)
{
    dl_ble_request_t request = {.action = action, .link_id = shown->link_id};
    return submit(&request);
}
static bool same_address(dl_ble_addr_t a, dl_ble_addr_t b) { return !memcmp(&a, &b, sizeof(a)); }
static void peer_label(const dl_ble_peer_t *peer, char *out, size_t capacity)
{
    const char *maker = dl_ble_maker_name(peer->maker);
    if (peer->name[0]) snprintf(out, capacity, "%s", peer->name);
    else if (maker) snprintf(out, capacity, tr("%s device"), maker);
    else snprintf(out, capacity, "%s", tr("Unnamed device"));
}
static void address_label(dl_ble_addr_t address, char *out, size_t capacity)
{
    char raw[18];
    if (ui.peer_name[0] && same_address(address, ui.named)) {
        snprintf(out, capacity, "%s", ui.peer_name);
        return;
    }
    for (unsigned i = 0; i < shown->near_count; ++i)
        if (same_address(shown->near[i].addr, address) && shown->near[i].name[0]) {
            snprintf(out, capacity, "%s", shown->near[i].name);
            return;
        }
    dl_ble_format_addr(address, raw);
    snprintf(out, capacity, "%s", raw);
}
static void uuid_label(const char *uuid, char *out, size_t capacity)
{
    const char *name = dl_ble_uuid_name(uuid);
    if (name) snprintf(out, capacity, "%s", tr(name));
    else if (strlen(uuid) > 8) snprintf(out, capacity, tr("Custom %.8s"), uuid);
    else snprintf(out, capacity, tr("Custom %s"), uuid);
}
static void abilities(uint8_t properties, bool live, char *out, size_t capacity)
{
    snprintf(out, capacity, "%s%s%s%s",
             properties & DL_BLE_READ ? tr("read  ") : "",
             properties & (DL_BLE_WRITE | DL_BLE_WRITE_NR) ? tr("write  ") : "",
             properties & (DL_BLE_NOTIFY | DL_BLE_INDICATE) ? tr("live updates  ") : "",
             live ? tr("/ on") : "");
    if (!out[0]) snprintf(out, capacity, "%s", tr("no access"));
}
/* Common values read better as a quantity than as bytes. */
static void reading(const char *uuid, const uint8_t *v, unsigned n, char *out, size_t capacity)
{
    unsigned id = strlen(uuid) == 6 ? (unsigned)strtoul(uuid + 2, NULL, 16) : 0;
    if (id == 0x2A19 && n == 1) snprintf(out, capacity, "%u%%", v[0]);
    else if (id == 0x2A6E && n == 2) {
        int hundredths = (int16_t)(v[0] | v[1] << 8);
        snprintf(out, capacity, "%s%d.%02d C", hundredths < 0 ? "-" : "", abs(hundredths) / 100, abs(hundredths) % 100);
    } else if (id == 0x2A6F && n == 2) {
        unsigned hundredths = (unsigned)(v[0] | v[1] << 8);
        snprintf(out, capacity, "%u.%02u%%", hundredths / 100, hundredths % 100);
    } else if (id == 0x2A37 && n >= 2)
        snprintf(out, capacity, tr("%u bpm"), (v[0] & 1) && n >= 3 ? (unsigned)(v[1] | v[2] << 8) : v[1]);
    else if (id == 0x2A2B && n >= 7)
        snprintf(out, capacity, "%04u-%02u-%02u %02u:%02u:%02u", (unsigned)(v[0] | v[1] << 8), v[2], v[3], v[4],
                 v[5], v[6]);
    else dl_ble_format_value(v, n, out, capacity);
}
static const dl_ble_chr_t *selected_value(void)
{
    for (unsigned i = 0; i < shown->chr_count; ++i)
        if (shown->chars[i].handle == ui.value) return &shown->chars[i];
    return NULL;
}

static void menu(void)
{
    const dl_ble_view_t *v = shown;
    bool wifi = v->state == DL_BLE_OFF && (dl_radio_owner() & DL_RADIO_WIFI);
    bool available = wifi && dl_radio_paired_available();
    text(ui.parent, 9, 3, v->wifi_paired ? tr("Paired BLE + Wi-Fi") : tr(dl_ble_state_name(v->state)), false, KIT_PAPER);
    if (v->state == DL_BLE_FAULT) {
        fitted(ui.parent, 9, 27, 300, tr("Restart Daylight to use Bluetooth again."), true, KIT_MUTED);
        return;
    }
    fitted(ui.parent, 9, 24, 300,
           ui.feedback[0] ? tr(ui.feedback)
           : v->notice[0] && strcmp(v->notice, N_("Bluetooth off")) ? tr(v->notice)
           : available   ? tr("Read from a paired device")
           : wifi         ? tr("Wi-Fi is on / one radio at a time")
                          : tr("Find devices or let a phone connect"),
           true, KIT_YELLOW);
    lv_obj_t *items = list(42);
    int i = 0;
    char line[48], name[32];
    switch (v->state) {
    case DL_BLE_STARTING:
    case DL_BLE_STOPPING:
        text(items, 4, 10, tr("One moment..."), false, KIT_MUTED);
        return;
    case DL_BLE_CONNECTING:
        row(items, i++, tr("Cancel connecting"), DROP, true);
        break;
    case DL_BLE_CONNECTED:
        address_label(v->peer, name, sizeof(name));
        snprintf(line, sizeof(line), tr("Open %.24s"), v->peripheral ? tr("phone link") : name);
        row(items, i++, line, OPEN_LINK, true);
        row(items, i++, tr("Disconnect"), DROP, false);
        break;
    case DL_BLE_SCANNING:
        row(items, i++, tr("Show nearby devices"), SCAN, true);
        break;
    default:
        if (v->wifi_paired) break;
        if (wifi) {
            if (available) row(items, i++, tr("Use paired BLE"), WIFI_PAIRED, true);
            row(items, i++, tr("Turn Wi-Fi off"), WIFI_OFF, !available);
            return;
        }
        row(items, i++, tr("Find devices"), SCAN, true);
        row(items, i++, v->state == DL_BLE_ADVERTISING ? tr("Phone link / visible") : tr("Let a phone connect"),
            v->state == DL_BLE_ADVERTISING ? OPEN_LINK : SHOW, false);
        break;
    }
    if (v->state != DL_BLE_OFF) {
        snprintf(line, sizeof(line), tr("Paired devices / %u"), v->bond_count);
        row(items, i++, line, PAIRED_LIST, v->wifi_paired && v->state == DL_BLE_READY);
    }
    row(items, i++, v->state == DL_BLE_OFF ? tr("Turn Bluetooth on") : tr("Turn Bluetooth off"), POWER, false);
}
static void nearby(void)
{
    const dl_ble_view_t *v = shown;
    bool scanning = v->state == DL_BLE_SCANNING;
    header(tr("Nearby devices"));
    button(ui.parent, 178, 0, 70, 29, scanning ? tr("Stop") : tr("Rescan"), scanning ? STOP_SCAN : SCAN, KIT_PANEL, true);
    lv_obj_t *l = list(34);
    int i = 0;
    for (; i < v->near_count; ++i) {
        const dl_ble_peer_t *peer = &v->near[i];
        char name[40], detail[96];
        peer_label(peer, name, sizeof(name));
        snprintf(detail, sizeof(detail), tr("%s signal  /  %d dBm%s"),
                 peer->rssi >= -60 ? tr("Strong") : peer->rssi >= -78 ? tr("Good") : tr("Weak"), peer->rssi,
                 peer->connectable ? "" : tr("  /  broadcast only"));
        lv_obj_t *tile = entry(l, i, name, detail, SELECT_NEAR + i);
        lv_obj_set_width(lv_obj_get_child(tile, 1), 211);
        fitted(tile, 226, 6, 67, peer->connectable ? tr("Connect") : tr("Info"), true, KIT_SKY);
    }
    if (ui.feedback[0]) {
        lv_obj_set_height(l, 117);
        if (ui.broadcast_address[0]) {
            fitted(ui.parent, 10, 154, 300, tr("This device only broadcasts."), true, KIT_YELLOW);
            fitted(ui.parent, 10, 170, 170, ui.feedback, false, KIT_PAPER);
            fitted(ui.parent, 185, 174, 125, ui.broadcast_address, true, KIT_MUTED);
        } else {
            fitted(ui.parent, 10, 155, 300, tr(ui.feedback), true, KIT_YELLOW);
        }
        return;
    }
    text(l, 4, i * 45 + 6,
         scanning     ? (i ? tr("Still scanning...") : tr("Scanning..."))
         : i            ? tr("Tap a device to connect.")
                        : tr("No devices found. Rescan with the device awake."),
         true, KIT_YELLOW);
}
static void services(lv_obj_t *l, int first)
{
    const dl_ble_view_t *v = shown;
    int i = first;
    for (unsigned n = 0; n < v->svc_count; ++n) {
        char name[48];
        uuid_label(v->services[n].uuid, name, sizeof(name));
        row(l, i++, name, SELECT_SERVICE + (int)n, false);
    }
    if (!v->svc_count)
        text(l, 4, i * 42 + 10, v->busy ? tr("Reading services...") : tr("No services listed."), true, KIT_MUTED);
    else if (v->more_services)
        text(l, 4, i * 42 + 6, tr("More services exist than fit here."), true, KIT_MUTED);
}
static void device(void)
{
    const dl_ble_view_t *v = shown;
    char name[32];
    address_label(v->state == DL_BLE_CONNECTED ? v->peer : ui.named, name, sizeof(name));
    header(name);
    status_line(30);
    if (v->state != DL_BLE_CONNECTED) {
        text(ui.parent, 10, 58, tr("Connecting..."), false, KIT_MUTED);
        fitted(ui.parent, 10, 84, 300, tr("Keep the device awake and close by."), true, KIT_MUTED);
        button(ui.parent, 10, 112, 300, 40, tr("Cancel"), DROP, KIT_PANEL, false);
        return;
    }
    if (v->wifi_paired)
        fitted(ui.parent, 10, 54, 146, tr("Encrypted / read-only"), true, KIT_MUTED);
    else button(ui.parent, 10, 44, 146, 30, v->bonded ? tr("Paired") : v->encrypted ? tr("Encrypted") : tr("Pair"), PAIR,
                v->encrypted ? KIT_PANEL : KIT_ROYAL, false);
    button(ui.parent, 164, 44, 146, 30, tr("Disconnect"), DROP, KIT_PANEL, false);
    services(list(80), 0);
}
static void values(void)
{
    const dl_ble_view_t *v = shown;
    char name[48];
    uuid_label(ui.service_uuid, name, sizeof(name));
    header(name);
    status_line(30);
    lv_obj_t *l = list(44);
    int i = 0;
    for (; i < v->chr_count; ++i) {
        char detail[48];
        uuid_label(v->chars[i].uuid, name, sizeof(name));
        uint8_t properties = v->chars[i].properties;
        if (v->wifi_paired) properties &= DL_BLE_READ;
        abilities(properties, v->chars[i].subscribed, detail, sizeof(detail));
        entry(l, i, name, detail, SELECT_VALUE + i);
    }
    if (!i) text(l, 4, 10, v->busy ? tr("Reading this service...") : tr("Nothing to show in this service."), true, KIT_MUTED);
    else if (v->more_chars) text(l, 4, i * 45 + 6, tr("More values exist than fit here."), true, KIT_MUTED);
}
static void value_page(void)
{
    const dl_ble_view_t *v = shown;
    const dl_ble_chr_t *chr = selected_value();
    char name[48], line[96];
    uuid_label(ui.value_uuid, name, sizeof(name));
    header(name);
    status_line(30);
    lv_obj_t *box = rect(ui.parent, 10, 44, 300, 52, KIT_PANEL);
    if (v->value_handle == ui.value) {
        reading(ui.value_uuid, v->value, v->value_len, line, sizeof(line));
        fitted(box, 9, 5, 282, line, false, KIT_PAPER);
        char raw[96];
        size_t used = (size_t)snprintf(raw, sizeof(raw), tr_n(v->value_len, "%u byte%s  ", "%u bytes%s  "), v->value_len,
                                       v->value_truncated ? "+" : "");
        for (unsigned i = 0; i < v->value_len && used + 4 < sizeof(raw); ++i)
            used += (size_t)snprintf(raw + used, sizeof(raw) - used, "%02X ", v->value[i]);
        fitted(box, 9, 31, 282, raw, true, KIT_MUTED);
    } else
        text(box, 9, 16, tr("No value yet"), false, KIT_MUTED);
    if (!chr) return;
    const char *labels[3];
    int ids[3], count = 0;
    if (chr->properties & DL_BLE_READ) { labels[count] = tr("Read"); ids[count++] = READ; }
    if (!v->wifi_paired && (chr->properties & (DL_BLE_WRITE | DL_BLE_WRITE_NR))) { labels[count] = tr("Write"); ids[count++] = WRITE; }
    if (!v->wifi_paired && (chr->properties & (DL_BLE_NOTIFY | DL_BLE_INDICATE))) {
        labels[count] = chr->subscribed ? tr("Live: on") : tr("Live: off");
        ids[count++] = LIVE;
    }
    for (int i = 0; i < count; ++i) {
        int width = (300 - (count - 1) * 8) / count;
        button(ui.parent, 10 + i * (width + 8), 104, width, 38, labels[i], ids[i], i ? KIT_PANEL : KIT_ROYAL, false);
    }
    abilities(chr->properties, chr->subscribed, line, sizeof(line));
    fitted(ui.parent, 10, 152, 300,
           v->wifi_paired ? tr("Encrypted / read-only") : count ? line : tr("This value cannot be read or changed."),
           true, KIT_MUTED);
    fitted(ui.parent, 10, 168, 300, ui.value_uuid, true, KIT_MUTED);
}
static void code_typed(const char *text, void *context);
static void pairing(void)
{
    const dl_ble_view_t *v = shown;
    char name[32], line[72];
    address_label(v->peer, name, sizeof(name));
    snprintf(line, sizeof(line), tr("Pair with %.30s"), name);
    fitted(ui.parent, 10, 6, 236, line, false, KIT_PAPER);
    button(ui.parent, 254, 0, 58, 29, tr("Cancel"), NO, KIT_PANEL, true);
    if (v->pairing == DL_PAIR_INPUT) {
        /* The other device shows the code. Cancel refuses the pairing. */
        snprintf(line, sizeof(line), tr("Code shown on %.24s"), name);
        lv_obj_clean(ui.parent);
        ui.input = keyboard_open(ui.parent, &(keyboard_t){.title = line, .limit = 6, .accept = tr("Pair"),
                                 .kind = KEYS_DIGITS, .done = code_typed});
        return;
    }
    snprintf(line, sizeof(line), "%03lu %03lu", (unsigned long)(v->passkey / 1000), (unsigned long)(v->passkey % 1000));
    lv_obj_t *code = text(ui.parent, 0, 44, line, false, KIT_PAPER);
    lv_obj_set_style_text_font(code, &day_pixel_title, 0);
    lv_obj_set_style_text_letter_space(code, 3, 0);
    lv_obj_align(code, LV_ALIGN_TOP_MID, 0, 44);
    if (v->pairing == DL_PAIR_COMPARE) {
        fitted(ui.parent, 10, 86, 300, tr("Does the other device show the same code?"), true, KIT_YELLOW);
        button(ui.parent, 10, 112, 142, 44, tr("No"), NO, KIT_PANEL, false);
        button(ui.parent, 160, 112, 150, 44, tr("Yes, pair"), YES, KIT_ROYAL, false);
    } else {
        fitted(ui.parent, 10, 86, 300, tr("Type this code on the other device."), true, KIT_YELLOW);
        fitted(ui.parent, 10, 104, 300, tr("This screen closes when pairing finishes."), true, KIT_MUTED);
    }
}
static void paired(void)
{
    const dl_ble_view_t *v = shown;
    header(tr("Paired devices"));
    lv_obj_t *l = list(34);
    int i = 0;
    for (; i < v->bond_count; ++i) {
        char name[32], raw[18];
        address_label(v->bonds[i], name, sizeof(name));
        dl_ble_format_addr(v->bonds[i], raw);
        bool linked = v->state == DL_BLE_CONNECTED && same_address(v->bonds[i], v->peer);
        entry(l, i, name, linked ? tr("Connected now") : raw, SELECT_BOND + i);
    }
    text(l, 4, i * 45 + 6,
         ui.feedback[0] ? tr(ui.feedback) : v->wifi_paired ? tr("Wi-Fi stays connected")
         : i ? tr("Pairings are kept until you forget them.") : tr("Nothing paired yet. Connect, then choose Pair."),
         true, KIT_YELLOW);
    if (!i && !v->wifi_paired && v->state == DL_BLE_READY)
        row(l, 1, tr("Find devices"), SCAN, true);
}
static void bond(void)
{
    char name[32], raw[18];
    address_label(ui.bond, name, sizeof(name));
    dl_ble_format_addr(ui.bond, raw);
    header(ui.confirming ? tr("Forget pairing?") : name);
    fitted(ui.parent, 10, 40, 300, raw, true, KIT_MUTED);
    if (ui.confirming) {
        fitted(ui.parent, 10, 62, 300, tr("The devices will need to pair again."), true, KIT_PAPER);
        button(ui.parent, 10, 104, 142, 40, tr("Keep"), BACK, KIT_PANEL, false);
        button(ui.parent, 160, 104, 150, 40, tr("Forget"), REALLY_FORGET, KIT_ROYAL, false);
        return;
    }
    fitted(ui.parent, 10, 62, 300,
           shown->wifi_paired ? tr("Read values with Wi-Fi connected") : tr("Keys for this device are stored on the CoreS3."),
           true, KIT_PAPER);
    button(ui.parent, 10, 104, shown->wifi_paired ? 300 : 142, 40, tr("Connect"), CONNECT_BOND, KIT_ROYAL, false);
    if (!shown->wifi_paired) button(ui.parent, 160, 104, 150, 40, tr("Forget"), FORGET, KIT_PANEL, false);
    status_line(160);
}
static void phone(void)
{
    const dl_ble_view_t *v = shown;
    bool linked = v->state == DL_BLE_CONNECTED && v->peripheral, visible = v->state == DL_BLE_ADVERTISING;
    char line[160], value[72];
    header(tr("Phone link"));
    fitted(ui.parent, 10, 30, 300, v->name[0] ? v->name : "Daylight", false, KIT_PAPER);
    fitted(ui.parent, 10, 52, 300,
           linked    ? (v->encrypted ? tr("Connected / encrypted") : tr("Connected"))
           : visible ? tr("Visible / waiting for a phone to connect")
                     : tr("Hidden"),
           true, KIT_YELLOW);
    if (linked && v->echo_writes && v->value_len) {
        dl_ble_format_value(v->value, v->value_len, value, sizeof(value));
        snprintf(line, sizeof(line), tr("Last message: %s"), value);
    } else
        snprintf(line, sizeof(line), "%s", tr("No message yet"));
    fitted(ui.parent, 10, 68, 300, line, true, KIT_PAPER);
    snprintf(line, sizeof(line), tr("Received %lu  /  sent %lu  /  read %lu"), (unsigned long)v->echo_writes,
             (unsigned long)v->echo_notifies, (unsigned long)v->echo_reads);
    fitted(ui.parent, 10, 84, 300, line, true, KIT_MUTED);
    if (linked) {
        button(ui.parent, 10, 104, 146, 38, tr("Send message"), SEND, KIT_ROYAL, false);
        button(ui.parent, 164, 104, 146, 38, tr("Disconnect"), DROP, KIT_PANEL, false);
        button(ui.parent, 10, 148, 300, 30, tr("Browse the phone's services"), BROWSE, KIT_PANEL, true);
    } else {
        button(ui.parent, 10, 104, 300, 38, visible ? tr("Stop being visible") : tr("Become visible"),
               visible ? HIDE : SHOW, visible ? KIT_PANEL : KIT_ROYAL, false);
        fitted(ui.parent, 10, 150, 300, tr("On the phone, use a Bluetooth LE app and"), true, KIT_MUTED);
        fitted(ui.parent, 10, 164, 300, tr("connect to the name above. Service a8ff0001."), true, KIT_MUTED);
    }
    fitted(ui.parent, 10, 184, 300, ui.feedback[0] ? tr(ui.feedback) : linked ? tr(v->notice) : "", true, KIT_YELLOW);
}
static void typed(const char *text, void *context);
static void editor(void)
{
    ui.input = keyboard_open(ui.parent, &(keyboard_t){
        .title = ui.feedback[0] ? tr(ui.feedback) : ui.sending ? tr("Message to phone") : tr("New value"),
        .value = ui.draft, .hint = tr("Text, or 0x.. for bytes"), .accept = ui.sending ? tr("Send") : tr("Write"),
        .limit = BLE_VALUE_MAX, .kind = KEYS_TEXT, .done = typed});
}
static void paint(void)
{
    if (!ui.parent) return;
    /* A page that is only being brought up to date keeps its scroll position
       and whatever a finger is resting on; the keyboard pages start afresh. */
    bool typing = ui.page == EDIT || (ui.page == PAIRING && shown->pairing == DL_PAIR_INPUT);
    kit_begin(ui.parent, typing ? KIT_FRESH : (uint32_t)ui.page);
    ui.input = NULL;
    switch (ui.page) {
    case MENU: menu(); break;
    case NEARBY: nearby(); break;
    case DEVICE: device(); break;
    case VALUES: values(); break;
    case VALUE: value_page(); break;
    case PAIRING: pairing(); break;
    case PAIRED: paired(); break;
    case BOND: bond(); break;
    case PHONE: phone(); break;
    case EDIT: editor(); break;
    }
    kit_end(ui.parent);
}
/* Signal strength changes constantly during a scan; only a change in what a
   row says is worth rebuilding the list for. */
static bool same_listing(const dl_ble_view_t *a, const dl_ble_view_t *b)
{
    if (a->state != b->state || a->near_count != b->near_count) return false;
    for (unsigned i = 0; i < a->near_count; ++i)
        if (!same_address(a->near[i].addr, b->near[i].addr) || strcmp(a->near[i].name, b->near[i].name) ||
            a->near[i].connectable != b->near[i].connectable || a->near[i].maker != b->near[i].maker)
            return false;
    return true;
}
/* The Bluetooth service says when its state changed (events.h). */
static void changed(unsigned which, void *user)
{
    (void)user;
    if (!ui.parent || !shown) return;
    dl_ble_view_t *incoming = arriving;
    dl_ble_snapshot(incoming);
    if (incoming->revision == shown->revision) {
        if ((which & EVENT_WIFI) && ui.page == MENU) paint();
        return;
    }
    bool quiet = ui.page == NEARBY && incoming->state == DL_BLE_SCANNING && same_listing(shown, incoming);
    bool linked = incoming->state == DL_BLE_CONNECTED;
    bool leaving_paired = shown->wifi_paired && !incoming->wifi_paired;
    arriving = shown;
    shown = incoming;
    if (leaving_paired) {
        ui.opening_paired = false;
        route(MENU);
        return;
    }
    if (ui.opening_paired) {
        if (incoming->wifi_paired && incoming->state == DL_BLE_READY) {
            ui.opening_paired = false;
            route(PAIRED);
            return;
        }
        if (incoming->state == DL_BLE_OFF || incoming->state == DL_BLE_FAULT) ui.opening_paired = false;
    }
    if (incoming->pairing != DL_PAIR_NONE && ui.page != PAIRING) {
        ui.resume = ui.page == EDIT ? ui.edit_from : ui.page;
        route(PAIRING);
        return;
    }
    if (incoming->pairing == DL_PAIR_NONE && ui.page == PAIRING) {
        route(linked ? ui.resume : MENU);
        return;
    }
    if (ui.page == EDIT && ui.sending &&
        (!linked || !incoming->peripheral || incoming->link_id != ui.link)) {
        route(PHONE);
        return;
    }
    if (ui.page == DEVICE || ui.page == VALUES || ui.page == VALUE || (ui.page == EDIT && !ui.sending)) {
        bool waiting = ui.page == DEVICE && !ui.link;
        if (linked && (waiting || incoming->link_id == ui.link)) ui.link = incoming->link_id;
        else if (!waiting) {
            route(MENU);
            return;
        } else if (incoming->state != DL_BLE_CONNECTING && lv_tick_elaps(ui.asked) > 1500) {
            // The attempt ended without a link. Go back to where it was chosen.
            page_t origin = ui.connect_from;
            ui.page = origin;
            paint();
            return;
        }
    }
    /* Text being typed is not rebuilt under the user's fingers. */
    if (ui.page == EDIT || quiet || (ui.page == PAIRING && keyboard_is_open())) return;
    paint();
}
static void open_link(void)
{
    ui.link = shown->link_id;
    route(shown->state == DL_BLE_CONNECTED && !shown->peripheral ? DEVICE : PHONE);
}
static void edit(bool sending)
{
    if (sending) ui.link = shown->link_id;
    ui.sending = sending;
    ui.edit_from = ui.page;
    ui.draft[0] = 0;
    route(EDIT);
}
static void typed(const char *text, void *context)
{
    (void)context;
    if (!text) {
        ble_app_back();
        return;
    }
    dl_ble_request_t request = {.action = ui.sending ? DL_BT_SEND : DL_BT_WRITE, .handle = ui.value,
                                .link_id = ui.link};
    snprintf(ui.draft, sizeof(ui.draft), "%s", text);
    int length = dl_ble_parse_value(ui.draft, request.value, sizeof(request.value));
    if (length <= 0) {
        keyboard_message(length ? tr("Use text, or 0x and hex pairs") : tr("Type something first"));
        return;
    }
    request.length = (uint8_t)length;
    if (submit(&request)) route(ui.edit_from);
}
static void code_typed(const char *text, void *context)
{
    (void)context;
    if (!text) simple(DL_BT_REJECT);
    else if (strlen(text) != 6) keyboard_message(tr("The code has six digits."));
    else {
        dl_ble_request_t request = {.action = DL_BT_APPROVE, .passkey = (uint32_t)strtoul(text, NULL, 10),
                                    .link_id = shown->link_id};
        submit(&request);
    }
}
bool ble_app_back(void)
{
    if (!ui.parent) return false;
    switch (ui.page) {
    case MENU: return false;
    case EDIT: route(ui.edit_from); break;
    case PAIRING: simple(DL_BT_REJECT); break;
    case VALUE: route(VALUES); break;
    case VALUES: route(DEVICE); break;
    case BOND:
        if (ui.confirming) {
            ui.confirming = false;
            paint();
        } else route(PAIRED);
        break;
    case NEARBY:
        if (shown->state == DL_BLE_SCANNING) simple(DL_BT_STOP_SCAN);
        route(MENU);
        break;
    default: route(MENU); break;
    }
    return true;
}
static void press(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    const dl_ble_view_t *v = shown;
    if (id >= SELECT_BOND && id < SELECT_BOND + v->bond_count) {
        ui.bond = v->bonds[id - SELECT_BOND];
        ui.confirming = false;
        route(BOND);
        return;
    }
    if (id >= SELECT_VALUE && id < SELECT_VALUE + v->chr_count) {
        const dl_ble_chr_t *chr = &v->chars[id - SELECT_VALUE];
        ui.value = chr->handle;
        snprintf(ui.value_uuid, sizeof(ui.value_uuid), "%s", chr->uuid);
        // Show the current reading straight away when there is one to fetch.
        if (chr->properties & DL_BLE_READ) {
            dl_ble_request_t request = {.action = DL_BT_READ, .handle = chr->handle, .link_id = v->link_id};
            dl_ble_submit(&request);
        }
        route(VALUE);
        return;
    }
    if (id >= SELECT_SERVICE && id < SELECT_SERVICE + v->svc_count) {
        const dl_ble_svc_t *service = &v->services[id - SELECT_SERVICE];
        dl_ble_request_t request = {.action = DL_BT_CHARS, .handle = service->start, .link_id = v->link_id};
        if (!submit(&request)) return;
        ui.service = service->start;
        snprintf(ui.service_uuid, sizeof(ui.service_uuid), "%s", service->uuid);
        route(VALUES);
        return;
    }
    if (id >= SELECT_NEAR && id < SELECT_NEAR + v->near_count) {
        const dl_ble_peer_t *peer = &v->near[id - SELECT_NEAR];
        if (!peer->connectable) {
            peer_label(peer, ui.feedback, sizeof(ui.feedback));
            dl_ble_format_addr(peer->addr, ui.broadcast_address);
            paint();
            return;
        }
        dl_ble_request_t request = {.action = DL_BT_CONNECT, .addr = peer->addr};
        if (!submit(&request)) return;
        peer_label(peer, ui.peer_name, sizeof(ui.peer_name));
        ui.named = peer->addr;
        ui.link = 0;
        ui.asked = lv_tick_get();
        ui.connect_from = NEARBY;
        route(DEVICE);
        return;
    }
    switch (id) {
    case BACK:
        ble_app_back();
        break;
    case POWER:
        if (simple(v->state == DL_BLE_OFF ? DL_BT_ON : DL_BT_OFF)) route(MENU);
        break;
    case WIFI_PAIRED:
        ui.opening_paired = simple(DL_BT_PAIRED_WITH_WIFI);
        break;
    case WIFI_OFF: {
        wf_request_t request = {.type = WF_DISABLE};
        note(wf_submit(&request) ? N_("Turning Wi-Fi off") : N_("Wi-Fi is busy / try again"));
        paint();
        break;
    }
    case SCAN:
        // An unfinished scan keeps running; this only shows what it found.
        if (v->state == DL_BLE_SCANNING || simple(DL_BT_SCAN_ACTIVE)) route(NEARBY);
        break;
    case STOP_SCAN:
        simple(DL_BT_STOP_SCAN);
        break;
    case SHOW:
        if (simple(DL_BT_ADVERTISE)) route(PHONE);
        break;
    case HIDE:
        simple(DL_BT_STOP_ADV);
        break;
    case OPEN_LINK:
        open_link();
        break;
    case DROP:
        if (!simple(DL_BT_DISCONNECT)) break;
        if (ui.page == DEVICE && !ui.link) route(ui.connect_from);
        else route(ui.page == PHONE ? PHONE : MENU);
        break;
    case PAIRED_LIST:
        route(PAIRED);
        break;
    case PAIR:
        if (v->encrypted) {
            note(v->bonded ? N_("Already paired with this device.") : N_("This link is already encrypted."));
            paint();
        } else simple(DL_BT_PAIR);
        break;
    case YES:
        simple(DL_BT_APPROVE);
        break;
    case NO:
        simple(DL_BT_REJECT);
        break;
    case READ: {
        dl_ble_request_t request = {.action = DL_BT_READ, .handle = ui.value, .link_id = v->link_id};
        submit(&request);
        break;
    }
    case WRITE:
        edit(false);
        break;
    case LIVE: {
        const dl_ble_chr_t *chr = selected_value();
        dl_ble_request_t request = {.action = chr && chr->subscribed ? DL_BT_UNSUBSCRIBE : DL_BT_SUBSCRIBE,
                                    .handle = ui.value, .link_id = v->link_id};
        submit(&request);
        break;
    }
    case SEND:
        edit(true);
        break;
    case BROWSE:
        if (simple(DL_BT_SERVICES)) {
            ui.link = v->link_id;
            route(DEVICE);
        }
        break;
    case CONNECT_BOND: {
        dl_ble_request_t request = {.action = DL_BT_CONNECT, .addr = ui.bond};
        if (!submit(&request)) break;
        if (!same_address(ui.bond, ui.named)) ui.peer_name[0] = 0;
        ui.named = ui.bond;
        ui.link = 0;
        ui.asked = lv_tick_get();
        ui.connect_from = BOND;
        route(DEVICE);
        break;
    }
    case FORGET:
        ui.confirming = true;
        paint();
        break;
    case REALLY_FORGET: {
        dl_ble_request_t request = {.action = DL_BT_FORGET, .addr = ui.bond};
        if (submit(&request)) route(PAIRED);
        break;
    }
    }
}
static void closed(lv_event_t *event)
{
    if (lv_event_get_target(event) == ui.parent) {
        ui.parent = NULL;
        ble_app_close();
    }
}
void ble_app_open(lv_obj_t *parent)
{
    ble_app_close();
    ui.parent = rect(parent, 0, 0, 320, 200, KIT_INK);
    lv_obj_add_event_cb(ui.parent, closed, LV_EVENT_DELETE, NULL);
    if (!room()) {
        text(ui.parent, 10, 80, tr("Not enough memory for Bluetooth"), true, KIT_YELLOW);
        return;
    }
    dl_ble_snapshot(shown);
    ui.link = shown->link_id;
    // Reopening the app returns to whatever the radio is in the middle of.
    ui.page = shown->pairing != DL_PAIR_NONE    ? PAIRING
              : shown->state == DL_BLE_SCANNING ? NEARBY
                                                 : MENU;
    ui.resume = MENU;
    paint();
    events_watch(EVENT_BLUETOOTH | EVENT_WIFI, changed, NULL);
}
void ble_app_close(void)
{
    events_unwatch(changed, NULL);
    if (ui.parent) {
        lv_obj_remove_event_cb(ui.parent, closed);
        lv_obj_delete(ui.parent);
    }
    free(screen_views);
    screen_views = shown = arriving = NULL;
    // The name of the last device stays so the menu can still call it by name.
    char name[sizeof(ui.peer_name)];
    dl_ble_addr_t named = ui.named;
    memcpy(name, ui.peer_name, sizeof(name));
    memset(&ui, 0, sizeof(ui));
    memcpy(ui.peer_name, name, sizeof(name));
    ui.named = named;
}

static bool ble_serves(unsigned id) { return id == 73; }
static void ble_host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id; (void)launch;
    ble_app_open(content);
}
const app_host_t ble_host = {.serves = ble_serves, .open = ble_host_open, .close = ble_app_close, .back = ble_app_back};
