#include "wifi_app.h"
#include "lang.h"
#include "events.h"
#include "kit.h"
#include "apps.h"
#include "wifi_service.h"
#include "os_stage.h"
#if DAYLIGHT_STAGE >= 4
#include "ble_service.h"
#endif
#include "pixel_font.h"
#include "touch_input.h"
#include "keyboard.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef enum { MENU, NEARBY, JOIN, SAVED, PROFILE, ADDRESS, HOTSPOT, EDIT, FORGET } page_t;
typedef enum { NAME, KEY, IP, MASK, GATE, DNS } field_t;
enum {
    BACK = 128,
    RADIO,
    SCAN,
    HIDDEN,
    PROFILES,
    ADDRESSING,
    AP_PAGE,
    RETRY,
    DISCONNECT,
    JOIN_ONCE,
    JOIN_SAVE,
    SECURITY,
    EDIT_NAME,
    EDIT_KEY,
    IP_MODE,
    EDIT_IP,
    EDIT_MASK,
    EDIT_GATE,
    EDIT_DNS,
    APPLY_IP,
    START_AP,
    STOP_AP,
    REVEAL,
    JOIN_PROFILE,
    DROP_PROFILE,
    REALLY_DROP,
    RETURN,
    BLUETOOTH_OFF,
    SELECT_NETWORK = 200,
    SELECT_PROFILE = 220
};
static struct {
    lv_obj_t *parent, *input;
    page_t page;
    field_t field;
    wf_view_t view;
    wf_request_t draft;
    wf_address_t address;
    unsigned profile;
    bool hidden, reveal, from_scan;
    char feedback[72];
    void (*done)(void);
} ui;
static void paint(void);

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, int fill)
{
    return kit_box(p, x, y, w, h, fill);
}
static lv_obj_t *text(lv_obj_t *p, int x, int y, const char *s, bool small, int color)
{
    return kit_label(p, x, y, s, small ? KIT_SMALL : KIT_BODY, color);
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
static void row(lv_obj_t *container, int index, const char *name, int id)
{
    lv_obj_t *b = button(container, 0, index * 42, 302, 39, name, id,
                         id == SCAN || id == JOIN_PROFILE ? KIT_ROYAL : KIT_PANEL, false);
    lv_obj_align(lv_obj_get_child(b, 0), LV_ALIGN_LEFT_MID, 12, 0);
}
static void note(const char *s)
{
    snprintf(ui.feedback, sizeof(ui.feedback), "%s", s);
}
static void route(page_t page)
{
    ui.page = page;
    note("");
    paint();
}
static void header(const char *title)
{
    text(ui.parent, 10, 7, title, false, KIT_PAPER);
    button(ui.parent, 254, 0, 58, 29, tr("Back"), BACK, KIT_PANEL, true);
}
static void footer(int y)
{
    text(ui.parent, 9, y, tr(ui.feedback[0] ? ui.feedback : ui.view.notice), true, KIT_YELLOW);
}
/* A network's name is 32 bytes of anything. What the fonts can draw is shown
   as it is; any other byte is shown as its number, so two networks never look alike. */
static void display_name(char *out, size_t cap, const char *ssid)
{
    size_t end = 0, length = strlen(ssid);
    for (size_t i = 0; i < length;) {
        uint32_t code = 0;
        size_t size = pixel_font_next((const uint8_t *)ssid + i, length - i, &code);
        if (size && code >= 32 && code != '\\' && pixel_font_has(code)) {
            if (end + size >= cap) break;
            memcpy(out + end, ssid + i, size);
            end += size;
            i += size;
        } else {
            if (end + 4 >= cap) break;
            end += (size_t)snprintf(out + end, cap - end, "\\x%02X", (unsigned char)ssid[i]);
            ++i;
        }
    }
    out[end] = 0;
}
/* The radio serves Wi-Fi or Bluetooth, one at a time. */
static bool bluetooth_holds_radio(void)
{
#if DAYLIGHT_STAGE >= 4
    return ui.view.state == WF_OFF && dl_radio_owner() == DL_RADIO_BLE;
#else
    return false;
#endif
}
static void menu(void)
{
    bool bluetooth = bluetooth_holds_radio();
    char name[130];
    const char *title = tr(wf_state_name(ui.view.state));
    if (ui.view.state == WF_READY && ui.view.connected.ssid[0]) {
        display_name(name, sizeof(name), ui.view.connected.ssid);
        title = name;
    }
    kit_fitted(ui.parent, 9, 3, ui.done ? 233 : 302, title, KIT_BODY, KIT_PAPER);
    text(ui.parent, 9, 24,
         ui.view.state == WF_FAULT ? tr(ui.view.notice)
         : ui.feedback[0]           ? tr(ui.feedback)
         : bluetooth         ? tr("Bluetooth is on / one radio at a time")
         : ui.view.notice[0] ? tr(ui.view.notice)
         : ui.view.rejoin    ? tr("Rejoins this network after a restart")
                             : tr("2.4 GHz / saved networks rejoin at start"),
         true, KIT_YELLOW);
    if (ui.done)
        button(ui.parent, 247, 0, 65, 30, tr("Done"), RETURN, KIT_ROYAL, true);
    if (ui.view.state == WF_FAULT) return;
    lv_obj_t *items = list(42);
    int i = 0;
    if (bluetooth)
        row(items, i++, tr("Turn Bluetooth off"), BLUETOOTH_OFF);
    if (ui.view.state == WF_OFF || ui.view.state == WF_IDLE)
        row(items, i++, ui.view.state == WF_OFF ? tr("Find Wi-Fi networks") : tr("Scan nearby"), SCAN);
    if (ui.view.state == WF_AP)
        row(items, i++, tr("Access point details"), AP_PAGE);
    else if (ui.view.state != WF_OFF && ui.view.state != WF_IDLE)
        row(items, i++, tr("Disconnect / cancel"), DISCONNECT);
    row(items, i++, tr("Saved networks"), PROFILES);
    if (ui.view.state == WF_IDLE || ui.view.state == WF_OFF)
        row(items, i++, tr("Add hidden network"), HIDDEN);
    row(items, i++, tr("IP and DNS"), ADDRESSING);
    if (ui.view.state != WF_OFF)
        row(items, i++, tr("Turn radio off"), RADIO);
    row(items, i++, ui.view.retry ? tr("Auto retry: on") : tr("Auto retry: off"), RETRY);
    if (ui.view.state == WF_OFF || ui.view.state == WF_IDLE)
        row(items, i++, tr("Local access point"), AP_PAGE);
}
static int saved_profile(const wf_network_t *network)
{
    for(unsigned i=0;i<ui.view.profiles;i++){
        const wf_network_t *saved=&ui.view.saved[i];
        if(saved->auth==network->auth && !strcmp(saved->ssid,network->ssid))return (int)i;
    }
    return -1;
}
static void nearby(void)
{
    header(tr("Nearby networks"));
    if (ui.view.state == WF_IDLE) button(ui.parent, 178, 0, 70, 30, tr("Rescan"), SCAN, KIT_PANEL, true);
    lv_obj_t *l = list(34);
    if (ui.view.state == WF_SCAN) {
        text(l, 4, 12, tr("Scanning 2.4 GHz..."), false, KIT_MUTED);
        return;
    }
    int i = 0;
    for (; i < ui.view.count; ++i) {
        char name[130], line[66];
        const wf_network_t *n = &ui.view.rows[i];
        display_name(name, sizeof(name), n->ssid);
        snprintf(line, sizeof(line), "%.36s", name);
        lv_obj_t *b = button(l, 0, i * 45, 302, 41, "", SELECT_NETWORK + i, KIT_PANEL, true);
        lv_obj_t *label = text(b, 9, 2, line, false, KIT_PAPER);
        lv_obj_set_width(label, 285);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        snprintf(line, sizeof(line), tr("%s%s  /  ch %u  /  %d dBm"),
                 saved_profile(n)>=0?tr("Saved  /  "):"", tr(wf_auth_name(n->auth)), n->channel, n->rssi);
        text(b, 9, 21, line, true, KIT_MUTED);
    }
    if (!i) {
        text(l, 3, 8, ui.view.notice[0] ? tr(ui.view.notice) : tr("No named networks"), true, KIT_MUTED);
        ++i;
    }
    button(l, 0, i * 45, 302, 36, tr("Add hidden network"), HIDDEN, KIT_ROYAL, false);
}
static const char *key_hint(void)
{
    return ui.draft.network.auth == WF_WPA2 ? N_("Use 8-63 bytes or a 64-digit hex key.") :
                                             N_("Use a passphrase of 8-63 bytes.");
}
static void join_page(void)
{
    header(ui.hidden ? tr("Hidden network") : tr("Join network"));
    char name[130];
    display_name(name, sizeof(name), ui.draft.network.ssid);
    lv_obj_t *l = list(32);
    char meta[66];
    const bool needs_name = !name[0];
    const bool ready = wf_valid_network(&ui.draft.network, ui.draft.password);
    if (ui.hidden) {
        snprintf(meta, sizeof(meta), tr("Name: %.36s"), needs_name ? tr("enter SSID") : name);
        button(l, 0, 0, 302, 35, meta, EDIT_NAME, needs_name ? KIT_ROYAL : KIT_PANEL, false);
        snprintf(meta, sizeof(meta), tr("Security: %s"), tr(wf_auth_name(ui.draft.network.auth)));
        button(l, 0, 38, 302, 31, meta, SECURITY, KIT_PANEL, false);
    } else {
        kit_fitted(l, 7, 2, 288, name, KIT_BODY, KIT_PAPER);
        kit_fitted(l, 7, 25, 288, tr(wf_auth_name(ui.draft.network.auth)), KIT_SMALL, KIT_MUTED);
    }
    int field_y = ui.hidden ? 72 : 46;
    if (ui.draft.network.auth == WF_UNSUPPORTED) {
        text(l, 7, field_y, tr("This security mode is unavailable."), true, KIT_YELLOW);
        return;
    }
    if (ui.draft.network.auth != WF_OPEN)
        button(l, 0, field_y, 302, 35, ui.draft.password[0] ? tr("Change passphrase") : tr("Enter passphrase"),
               EDIT_KEY, !needs_name && !ready ? KIT_ROYAL : KIT_PANEL, false);
    else
        text(l, 7, field_y + 8, tr("Open network / no link encryption"), true, KIT_YELLOW);
    kit_enable(button(l, 0, field_y + 54, 145, 37, tr("Join once"), JOIN_ONCE, KIT_ROYAL, false), ready);
    kit_enable(button(l, 151, field_y + 54, 151, 37, tr("Join + save"), JOIN_SAVE, KIT_PANEL, false), ready);
    const char *hint = needs_name ? tr("Enter the network name first.") :
                       !ready ? tr(key_hint()) :
                       tr("Save rejoins this network after a restart.");
    text(l, 3, field_y + 39, ui.feedback[0] ? tr(ui.feedback) : hint, true, KIT_MUTED);
}
static void saved(void)
{
    header(tr("Saved networks"));
    lv_obj_t *l = list(34);
    if (!ui.view.profiles)
        text(l, 5, 10, tr("No saved networks yet."), true, KIT_MUTED);
    for (unsigned i = 0; i < ui.view.profiles; ++i) {
        char name[130];
        display_name(name, sizeof(name), ui.view.saved[i].ssid);
        lv_obj_t *b = button(l, 0, (int)i * 40, 302, 36, "", SELECT_PROFILE + (int)i, KIT_PANEL, true);
        lv_obj_t *n = text(b, 8, 12, name, true, KIT_PAPER);
        lv_obj_set_width(n, 282);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    }
}
static void profile(void)
{
    header(ui.page == FORGET ? tr("Forget profile?") : tr("Network profile"));
    if (ui.profile >= ui.view.profiles) {
        text(ui.parent, 10, 57, tr("Profile unavailable"), true, KIT_MUTED);
        return;
    }
    char name[130];
    display_name(name, sizeof(name), ui.view.saved[ui.profile].ssid);
    lv_obj_t *n = text(ui.parent, 10, 45, name, true, KIT_PAPER);
    lv_obj_set_width(n, 290);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    if (ui.page == FORGET) {
        text(ui.parent, 10, 77, tr("Remove the session key and disconnect."), true, KIT_MUTED);
        button(ui.parent, 10, 117, 142, 40, tr("Cancel"), BACK, KIT_PANEL, false);
        button(ui.parent, 160, 117, 150, 40, tr("Forget"), REALLY_DROP, KIT_ROYAL, false);
    } else {
        text(ui.parent, 10, 74, tr(wf_auth_name(ui.view.saved[ui.profile].auth)), true, KIT_MUTED);
        button(ui.parent, 10, 104, 142, 40, tr("Connect"), JOIN_PROFILE, KIT_ROYAL, false);
        button(ui.parent, 160, 104, 150, 40, tr("Forget"), DROP_PROFILE, KIT_PANEL, false);
        footer(162);
    }
}
static void address_page(void)
{
    header(tr("IP and DNS"));
    lv_obj_t *l = list(34);
    int i = 0;
    char line[68];
    if (ui.view.connected.ssid[0]) {
        char station[130];
        display_name(station, sizeof(station), ui.view.connected.ssid);
        snprintf(line, sizeof(line), tr("%.36s  /  ch %u"), station, ui.view.connected.channel);
        text(l, 4, 1, line, true, KIT_PAPER);
        snprintf(line, sizeof(line), tr("%s  /  %d dBm"), tr(wf_auth_name(ui.view.connected.auth)),
                 ui.view.connected.rssi);
        text(l, 4, 16, line, true, KIT_MUTED);
        ++i;
    }
    if (ui.view.ip[0]) {
        snprintf(line, sizeof(line), "IP %s  GW %s", ui.view.ip, ui.view.gateway);
        text(l, 4, i * 42 + 1, line, true, KIT_PAPER);
        snprintf(line, sizeof(line), "DNS %s", ui.view.dns[0] ? ui.view.dns : tr("unknown"));
        text(l, 4, i * 42 + 16, line, true, KIT_MUTED);
        ++i;
    }
    row(l, i++, ui.address.fixed ? tr("Address: static") : tr("Address: DHCP"), IP_MODE);
    if (ui.address.fixed) {
        snprintf(line, sizeof(line), "IP  %s", ui.address.address);
        row(l, i++, line, EDIT_IP);
        snprintf(line, sizeof(line), tr("Mask  %s"), ui.address.mask);
        row(l, i++, line, EDIT_MASK);
        snprintf(line, sizeof(line), tr("Gateway  %s"), ui.address.gateway);
        row(l, i++, line, EDIT_GATE);
    }
    snprintf(line, sizeof(line), "DNS  %s", ui.address.dns[0] ? ui.address.dns : tr("Auto"));
    row(l, i++, line, EDIT_DNS);
    row(l, i++, tr("Apply settings"), APPLY_IP);
    text(l, 4, i * 42 + 2, ui.feedback[0] ? tr(ui.feedback) : tr("Apply while idle. Static IP needs DNS."),
         true, KIT_YELLOW);
}
static void hotspot(void)
{
    header(tr("Local access point"));
    if (ui.view.state == WF_AP) {
        text(ui.parent, 10, 37, ui.view.ap_name, false, KIT_PAPER);
        text(ui.parent, 10, 62, ui.reveal ? ui.view.ap_password : tr("Key hidden"), false, KIT_MUTED);
        text(ui.parent, 10, 91, ui.view.ip, true, KIT_MUTED);
        button(ui.parent, 10, 114, 142, 38, ui.reveal ? tr("Hide key") : tr("Show key"), REVEAL, KIT_PANEL,
               false);
        button(ui.parent, 160, 114, 150, 38, tr("Stop AP"), STOP_AP, KIT_ROYAL, false);
    } else {
        text(ui.parent, 10, 46, tr("Create a local WPA2 network."), true, KIT_PAPER);
        text(ui.parent, 10, 65, tr("A new access key is generated each time."), true, KIT_MUTED);
        button(ui.parent, 10, 104, 300, 40, tr("Start access point"), START_AP, KIT_ROYAL, false);
    }
    footer(171);
}
static char *field_buffer(size_t *cap)
{
    switch (ui.field) {
    case NAME:
        *cap = sizeof(ui.draft.network.ssid);
        return ui.draft.network.ssid;
    case KEY:
        *cap = sizeof(ui.draft.password);
        return ui.draft.password;
    case IP:
        *cap = 16;
        return ui.address.address;
    case MASK:
        *cap = 16;
        return ui.address.mask;
    case GATE:
        *cap = 16;
        return ui.address.gateway;
    default:
        *cap = 16;
        return ui.address.dns;
    }
}
static void leave_edit(const char *value);
static void typed(const char *text, void *context)
{
    (void)context;
    leave_edit(text);
}
static void editor(void)
{
    static const char *const titles[] = {N_("Network name"), N_("Passphrase"), N_("IPv4 address"),
                                           N_("Subnet mask"),  N_("Gateway"),    N_("DNS server")};
    size_t cap;
    char *s = field_buffer(&cap);
    /* The shared keyboard masks the passphrase and wipes its copy when it closes. */
    ui.input = keyboard_open(ui.parent, &(keyboard_t){.title = tr(titles[ui.field]), .value = s, .limit = cap - 1,
                             .kind = ui.field >= IP ? KEYS_ADDRESS : KEYS_TEXT, .secret = ui.field == KEY,
                             .done = typed});
}
static void paint(void)
{
    if (!ui.parent)
        return;
    kit_begin(ui.parent, ui.page == EDIT ? KIT_FRESH : (uint32_t)ui.page);
    ui.input = NULL;
    switch (ui.page) {
    case MENU:
        menu();
        break;
    case NEARBY:
        nearby();
        break;
    case JOIN:
        join_page();
        break;
    case SAVED:
        saved();
        break;
    case PROFILE:
    case FORGET:
        profile();
        break;
    case ADDRESS:
        address_page();
        break;
    case HOTSPOT:
        hotspot();
        break;
    case EDIT:
        editor();
        break;
    }
    kit_end(ui.parent);
}
/* The Wi-Fi service says when its state changed (events.h). */
static void changed(unsigned which, void *user)
{
    (void)which;
    (void)user;
    wf_view_t incoming;
    wf_read(&incoming);
    if (ui.parent && incoming.revision != ui.view.revision) {
        ui.view = incoming;
        if (incoming.state == WF_FAULT) route(MENU);
        else if (ui.page == MENU || ui.page == NEARBY || ui.page == HOTSPOT || ui.page == SAVED)
            paint();
    }
    wf_wipe(&incoming, sizeof(incoming));
}
static void edit(field_t field)
{
    ui.field = field;
    route(EDIT);
}
static void leave_edit(const char *value)
{
    if (value) {
        size_t cap;
        char *s = field_buffer(&cap);
        if (strlen(value) >= cap)
            return;
        wf_wipe(s, cap);
        snprintf(s, cap, "%s", value);
    }
    route(ui.field >= IP ? ADDRESS : JOIN);
}
static bool send_request(const wf_request_t *r)
{
    if (wf_submit(r))
        return true;
    note(N_("Busy / try again"));
    paint();
    return false;
}
static bool simple(wf_job_t type)
{
    wf_request_t r = {.type = type};
    return send_request(&r);
}
bool wifi_app_back(void)
{
    if (!ui.parent) return false;
    if (ui.page == MENU) {
        if (!ui.done) return false;
        void (*done)(void) = ui.done;
        wifi_app_close();
        done();
    } else if (ui.page == EDIT) {
        leave_edit(NULL);
    } else if (ui.page == FORGET) {
        route(PROFILE);
    } else if (ui.page == PROFILE) {
        route(ui.from_scan ? NEARBY : SAVED);
    } else if (ui.page == JOIN) {
        wf_wipe(&ui.draft,sizeof(ui.draft));
        route(ui.hidden ? MENU : NEARBY);
    } else {
        route(MENU);
    }
    return true;
}
static void press(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    if (id >= SELECT_PROFILE && id < SELECT_PROFILE + ui.view.profiles) {
        ui.from_scan = false;
        ui.profile = (unsigned)(id - SELECT_PROFILE);
        route(PROFILE);
        return;
    }
    if (id >= SELECT_NETWORK && id < SELECT_NETWORK + ui.view.count) {
        wf_wipe(&ui.draft, sizeof(ui.draft));
        ui.hidden = false;
        ui.draft.network = ui.view.rows[id - SELECT_NETWORK];
        int saved_index=saved_profile(&ui.draft.network);
        if(saved_index>=0){
            ui.profile=(unsigned)saved_index;
            ui.from_scan=true;
            route(PROFILE);
        } else route(JOIN);
        return;
    }
    switch (id) {
    case RETURN: {
        void (*done)(void) = ui.done;
        wifi_app_close();
        if (done)
            done();
        break;
    }
    case BACK:
        wifi_app_back();
        break;
#if DAYLIGHT_STAGE >= 4
    case BLUETOOTH_OFF: {
        dl_ble_request_t off = {.action = DL_BT_OFF};
        note(dl_ble_submit(&off) ? N_("Turning Bluetooth off") : N_("Bluetooth is busy / try again"));
        paint();
        break;
    }
#endif
    case RADIO:
        if (simple(ui.view.state == WF_OFF ? WF_ENABLE : WF_DISABLE))
            route(MENU);
        break;
    case SCAN:
        if (simple(WF_NEARBY))
            route(NEARBY);
        break;
    case HIDDEN:
        wf_wipe(&ui.draft, sizeof(ui.draft));
        ui.draft.network.auth = WF_WPA2;
        ui.hidden = true;
        route(JOIN);
        break;
    case SECURITY:
        ui.draft.network.auth = (wf_auth_t)((ui.draft.network.auth + 1) % 3);
        if (ui.draft.network.auth == WF_OPEN)
            wf_wipe(ui.draft.password, sizeof(ui.draft.password));
        paint();
        break;
    case EDIT_NAME:
        edit(NAME);
        break;
    case EDIT_KEY:
        edit(KEY);
        break;
    case JOIN_ONCE:
    case JOIN_SAVE:
        if (!wf_valid_network(&ui.draft.network, ui.draft.password)) {
            note(!ui.draft.network.ssid[0] ? N_("Enter the network name first.")
                                           : key_hint());
            paint();
            break;
        }
        ui.draft.type = WF_CONNECT;
        ui.draft.remember = id == JOIN_SAVE;
        if (send_request(&ui.draft)) {
            wf_wipe(&ui.draft, sizeof(ui.draft));
            route(MENU);
        }
        break;
    case PROFILES:
        route(SAVED);
        break;
    case JOIN_PROFILE:
    case REALLY_DROP: {
        wf_request_t r = {.type = id == JOIN_PROFILE ? WF_USE_PROFILE : WF_FORGET,
                          .index = (uint8_t)ui.profile};
        if (send_request(&r))
            route(id == JOIN_PROFILE ? MENU : SAVED);
        break;
    }
    case DROP_PROFILE:
        route(FORGET);
        break;
    case RETRY:
        if (simple(WF_RECONNECT))
            route(MENU);
        break;
    case DISCONNECT:
        if (simple(WF_DISCONNECT))
            route(MENU);
        break;
    case ADDRESSING:
        ui.address = ui.view.settings;
        route(ADDRESS);
        break;
    case IP_MODE:
        ui.address.fixed = !ui.address.fixed;
        paint();
        break;
    case EDIT_IP:
        edit(IP);
        break;
    case EDIT_MASK:
        edit(MASK);
        break;
    case EDIT_GATE:
        edit(GATE);
        break;
    case EDIT_DNS:
        edit(DNS);
        break;
    case APPLY_IP: {
        if (!wf_valid_address(&ui.address)) {
            note(N_("Check IP, mask, gateway and DNS."));
            paint();
            break;
        }
        wf_request_t r = {.type = WF_ADDRESS, .ip = ui.address};
        if (send_request(&r))
            route(MENU);
        break;
    }
    case AP_PAGE:
        ui.reveal = false;
        route(HOTSPOT);
        break;
    case START_AP:
        ui.reveal = false;
        if (simple(WF_START_AP))
            route(HOTSPOT);
        break;
    case STOP_AP:
        if (simple(WF_DISABLE))
            route(MENU);
        break;
    case REVEAL:
        ui.reveal = !ui.reveal;
        paint();
        break;
    }
}
static void closed(lv_event_t *event)
{
    if (lv_event_get_target(event) == ui.parent) {
        ui.parent = NULL;
        wifi_app_close();
    }
}
void wifi_app_open(lv_obj_t *parent)
{
    wifi_app_open_return(parent, NULL);
}
void wifi_app_open_return(lv_obj_t *parent, void (*done)(void))
{
    wifi_app_close();
    ui.parent = rect(parent, 0, 0, 320, 200, KIT_INK);
    ui.page = MENU;
    ui.done = done;
    wf_load_profiles();
    wf_read(&ui.view);
    paint();
    lv_obj_add_event_cb(ui.parent, closed, LV_EVENT_DELETE, NULL);
    events_watch(EVENT_WIFI, changed, NULL);
}
void wifi_app_close(void)
{
    events_unwatch(changed, NULL);
    if (ui.parent) {
        lv_obj_remove_event_cb(ui.parent, closed);
        lv_obj_delete(ui.parent);
    }
    wf_wipe(&ui, sizeof(ui));
}

static bool wifi_serves(unsigned id) { return id == 71; }
static void wifi_host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id; (void)launch;
    wifi_app_open(content);
}
const app_host_t wifi_host = {.serves = wifi_serves, .open = wifi_host_open, .close = wifi_app_close, .back = wifi_app_back};
