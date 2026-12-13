#include "network_tools.h"
#include "lang.h"
#include "events.h"
#include "apps.h"
#include "network_tools_io.h"
#include "network_tools_ui.h"
#include "wifi_service.h"
#include "wifi_app.h"
#include "files_app.h"
#include "keyboard.h"
#include "pixel_font.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    EDIT_HOST = 1,
    RUN,
    ZONE,
    APPLY,
    SEND_FILE,
    RECEIVE_FILE,
    PICK,
    START,
    END,
    ENABLE_AP,
    REVEAL,
    EDIT_NAME,
    WIFI_SETUP,
    STOP_AP,
    START_PHONE,
    STOP_PHONE,
    DISMISS_PHONE, LINK_DETAILS, ZONE_PRESETS, CLOSE_PANEL, PICK_BEFORE_AP, DISMISS_RECEIPT,
    ZONE_FIRST=100
};
typedef struct {
    char https[128], ntp[128];
    int zone;
} network_preferences_t;
#ifdef CONFIG_DAYLIGHT_EMODOT
enum { INITIAL_ZONE = 300 };
int network_saved_zone(void)
{
    network_preferences_t saved;
    if (!netui_load("prefs_v1", &saved, sizeof(saved)) || saved.zone < -720 || saved.zone > 840)
        return INITIAL_ZONE;
    return saved.zone;
}
#else
enum { INITIAL_ZONE = 0 };
#endif
static network_preferences_t prefs = {.ntp = "pool.ntp.org", .zone = INITIAL_ZONE};
static struct {
    lv_obj_t *root;
    lv_obj_t *phone_time;
    lv_timer_t *timer;
    unsigned id, volume;
    uint32_t generation;
    bool receive, picking, editing, reveal, has_selection, in_wifi, owned_hotspot;
    int edit, panel;
    bool share_on_ready, pick_send, user_session, receipt;
    uint32_t requested_at;
    char base[FILES_PATH], path[FILES_PATH], filename[72], message[84];
    net_result_t result;
    transfer_result_t transfer;
    wf_view_t wifi;
    phone_view_t phone;
} ui;
static unsigned dismissed_phone;
static void draw(void);
static void action(int id);
static void edit(int id, const char *label, const char *value, int len);
static void text(int x, int y, int width, const char *s, bool small, int c)
{
    netui_text(ui.root, x, y, width, s, small, c);
}
static lv_obj_t *button(int x, int y, int w, int h, const char *s, int act, int c)
{
    return netui_button(ui.root, x, y, w, h, s, act, action, c);
}
static void status(const char *s)
{
    snprintf(ui.message, sizeof(ui.message), "%s", s);
}
static void timezone(char out[24])
{
    int v = abs(prefs.zone);
    snprintf(out, 24, "UTC%c%02d:%02d", prefs.zone < 0 ? '-' : '+', v / 60, v % 60);
}
static void check_page(void)
{
    const bool online = ui.wifi.state == WF_READY;
    kit_fitted(ui.root, 8, 4, 141, tr(wf_state_name(ui.wifi.state)), KIT_BODY, KIT_PAPER);
    button(153, 0, 65, 34, "Wi-Fi", WIFI_SETUP, KIT_PANEL);
    button(224, 0, 88, 34, tr("Set host"), EDIT_HOST, KIT_PANEL);
    kit_fitted(ui.root, 9, 39, 301, prefs.https, KIT_SMALL, KIT_YELLOW);
    bool show_results = online && !ui.result.busy;
    const char *dns = show_results && ui.result.dns[0] ? tr(ui.result.dns) : tr("Not checked");
    const char *https = show_results && ui.result.https[0] ? tr(ui.result.https) : tr("Not checked");
    lv_obj_t *panel = netui_box(ui.root, 8, 53, 304, 79, KIT_PANEL);
    netui_text(panel, 8, 2, 290, "DNS", true, KIT_SKY);
    kit_fitted(panel, 8, 14, 288, ui.result.busy ? tr("Checking...") : dns, KIT_BODY, KIT_PAPER);
    netui_text(panel, 8, 40, 290, "HTTPS", true, KIT_SKY);
    const char *verdict = ui.result.busy ? tr("Checking...") : https;
    lv_point_t measure;
    lv_text_get_size(&measure, verdict, KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    kit_fitted(panel, 8, 53, 288, verdict, measure.x > 288 ? KIT_SMALL : KIT_BODY, KIT_PAPER);
    if (ui.message[0]) kit_fitted(ui.root, 9, 135, 300, tr(ui.message), KIT_SMALL, KIT_YELLOW);
    kit_enable(button(8, 154, 169, 40, !online ? tr("Connect Wi-Fi") : ui.result.busy ? tr("Checking...") : tr("Check HTTPS"),
                      online ? RUN : WIFI_SETUP, KIT_ROYAL), !online || !ui.result.busy);
    button(183, 154, 129, 40, tr("Link details"), LINK_DETAILS, KIT_PANEL);
}
static void clock_page(void)
{
    char zone[24];
    timezone(zone);
    text(9, 4, 200, tr("Time server"), true, KIT_MUTED);
    lv_obj_t *host = netui_text(ui.root, 9, 19, 140, prefs.ntp, true, KIT_PAPER);
    lv_label_set_long_mode(host, LV_LABEL_LONG_DOT);
    button(153, 0, 65, 30, "Wi-Fi", WIFI_SETUP, KIT_PANEL);
    button(224, 0, 88, 32, tr("Server"), EDIT_HOST, KIT_PANEL);
    text(9, 57, 122, zone, false, KIT_YELLOW);
    button(131, 50, 78, 34, tr("Presets"), ZONE_PRESETS, KIT_PANEL);
    button(215, 50, 97, 34, tr("Time zone"), ZONE, KIT_PANEL);
    const bool online = ui.wifi.state == WF_READY;
    const bool compared = online && ui.result.compared && !ui.result.busy;
    const char *summary = !online ? tr("Connect to Wi-Fi to compare the clock.") :
                          !compared ? tr("Review the difference before setting the clock.") :
                          ui.result.delta > 0 ? tr("Your clock is behind") :
                          ui.result.delta < 0 ? tr("Your clock is ahead") : tr("Your clock matches");
    if (compared) {
        lv_obj_t *panel = netui_box(ui.root, 8, 89, 304, 59, KIT_PANEL);
        netui_text(panel, 8, 4, 289, summary, false, KIT_PAPER);
        unsigned long long seconds = (unsigned long long)llabs(ui.result.delta);
        char difference[64], roundtrip[48];
        if (seconds >= 3600)
            snprintf(difference, sizeof(difference), tr("%llu h %02u min"), seconds / 3600, (unsigned)(seconds % 3600 / 60));
        else if (seconds >= 60)
            snprintf(difference, sizeof(difference), tr("%u min %02u s"), (unsigned)(seconds / 60), (unsigned)(seconds % 60));
        else
            snprintf(difference, sizeof(difference), tr("%u s"), (unsigned)seconds);
        if (ui.message[0]) {
            kit_fitted(panel, 8, 29, 288, tr(ui.message), KIT_BODY, KIT_YELLOW);
        } else {
            kit_fitted(panel, 8, 29, 183, difference, KIT_BODY, KIT_YELLOW);
            snprintf(roundtrip, sizeof(roundtrip), tr("RTT %lu ms"), (unsigned long)ui.result.rtt);
            kit_fitted(panel, 198, 33, 98, roundtrip, KIT_SMALL, KIT_MUTED);
        }
    } else {
        const char *detail = ui.message[0] ? ui.message : ui.result.clock;
        if (detail[0]) {
            lv_obj_t *message = netui_text(ui.root, 9, 90, 300, tr(detail), false, KIT_YELLOW);
            lv_obj_set_height(message, 58);
        } else {
            netui_text(ui.root, 9, 93, 300, summary, false, KIT_MUTED);
        }
    }
    const char *primary = !online ? tr("Connect Wi-Fi") : ui.result.busy ?
                          (ui.result.compared ? tr("Setting clock...") : tr("Comparing...")) : tr("Compare");
    kit_enable(button(8, 154, compared ? 145 : 304, 40, primary, online ? RUN : WIFI_SETUP,
                      compared ? KIT_PANEL : KIT_ROYAL), !online || !ui.result.busy);
    if (compared)
        button(163, 154, 149, 40, tr("Set clock"), APPLY, KIT_ROYAL);
}
static const int zone_offsets[]={0,60,120,180,240,300,330,345,360,420,480,540,570,600,720,-180,-240,-300,-360,-420,-480,-600};
static void settings_panel(void)
{
    bool zones=ui.panel==ZONE_PRESETS;
    text(8,7,220,zones?tr("UTC offset presets"):tr("Local link details"),false,KIT_PAPER);
    button(236,0,77,37,tr("Back"),CLOSE_PANEL,KIT_PANEL);
    if(zones){
        lv_obj_t *list=netui_box(ui.root,7,44,306,149,KIT_INK);
        lv_obj_add_flag(list,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_set_scroll_dir(list,LV_DIR_VER);
        lv_obj_set_scrollbar_mode(list,LV_SCROLLBAR_MODE_AUTO);
        for(size_t i=0;i<sizeof(zone_offsets)/sizeof(zone_offsets[0]);i++){
            int minutes=zone_offsets[i],v=abs(minutes);
            char label[20];
            snprintf(label,sizeof(label),"UTC%c%02d:%02d",minutes<0?'-':'+',v/60,v%60);
            netui_button(list,2+(i%2)*149,(int)(i/2)*41,145,38,label,ZONE_FIRST+(int)i,
                         action,minutes==prefs.zone?KIT_ROYAL:KIT_PANEL);
        }
    } else {
        char line[80];
        text(10,49,300,tr(wf_state_name(ui.wifi.state)),false,KIT_YELLOW);
        snprintf(line,sizeof(line),tr("Address   %s"),ui.wifi.ip[0]?ui.wifi.ip:tr("Unavailable"));
        text(10,80,296,line,false,KIT_PAPER);
        snprintf(line,sizeof(line),tr("Gateway   %s"),ui.wifi.gateway[0]?ui.wifi.gateway:tr("Unavailable"));
        text(10,105,296,line,false,KIT_PAPER);
        snprintf(line,sizeof(line),"DNS       %s",ui.wifi.dns[0]?ui.wifi.dns:tr("Unavailable"));
        text(10,130,296,line,false,KIT_PAPER);
        text(10,166,295,tr("Read directly from the Wi-Fi interface"),true,KIT_MUTED);
    }
}
static void phone_time(void)
{
    if (ui.transfer.active)
        lv_label_set_text_fmt(ui.phone_time, tr("Time left  %u:%02u"),
                              ui.transfer.left / 60, ui.transfer.left % 60);
    else
        lv_label_set_text(ui.phone_time, tr("Checking file..."));
}

static void phone_page(void)
{
    phone_phase_t phase = ui.phone.phase;
    if (phase == PHONE_DOWNLOAD || phase == PHONE_UPLOAD) {
        char line[68];
        const char *hint = phase == PHONE_UPLOAD ? tr("Verifying the return file...") :
                           ui.phone.page_opened ? tr("Tap Run transfer test") :
                           ui.phone.joined ? tr("Open in your phone browser") :
                           tr("Join Wi-Fi, then open");
        snprintf(line, sizeof(line), "Wi-Fi   %s", ui.wifi.ap_name);
        text(9, 3, 303, line, false, KIT_PAPER);
        lv_obj_t *card = netui_box(ui.root, 8, 26, 304, 73, KIT_ROYAL);
        netui_text(card, 9, 3, 280, tr("Wi-Fi password"), false, KIT_PAPER);
        lv_obj_t *digits = netui_text(card, 8, 21, 288, ui.wifi.ap_password, false, KIT_PAPER);
        lv_obj_set_style_text_font(digits, &day_pixel_clock, 0);
        lv_obj_set_style_text_align(digits, LV_TEXT_ALIGN_CENTER, 0);
        text(9, 103, 302, hint, false, KIT_MUTED);
        snprintf(line, sizeof(line), "http://%s:8080", ui.wifi.ip);
        text(9, 123, 302, line, false, KIT_PAPER);
        ui.phone_time = netui_text(ui.root, 9, 165, 162, "", false, KIT_MUTED);
        phone_time();
        button(174, 154, 138, 40, tr("Cancel test"), STOP_PHONE, KIT_PANEL);
        return;
    }
    const char *title = phase == PHONE_PASSED ? tr("Transfer verified") :
                        phase == PHONE_FAILED ? tr("Test stopped") :
                        phase == PHONE_CLEANUP ? tr("Finishing test") : tr("Starting phone test");
    text(10, 8, 300, title, false, phase == PHONE_FAILED ? KIT_YELLOW : KIT_PAPER);
    text(10, 48, 300, tr(ui.phone.detail), false, KIT_MUTED);
    if (phase == PHONE_FAILED) {
        if (ui.message[0])
            text(10, 105, 300, tr(ui.message), true, KIT_YELLOW);
        button(8, 154, 120, 40, tr("Done"), DISMISS_PHONE, KIT_PANEL);
        button(136, 154, 176, 40, tr("Try again"), START_PHONE, KIT_ROYAL);
    } else if (phase == PHONE_PASSED)
        button(8, 154, 304, 40, tr("Done"), DISMISS_PHONE, KIT_ROYAL);
    else if (phase == PHONE_STARTING)
        button(8, 154, 304, 40, tr("Cancel test"), STOP_PHONE, KIT_PANEL);
}
static void files_page(void)
{
    if (ui.phone.phase != PHONE_IDLE && ui.phone.serial != dismissed_phone) {
        phone_page();
        return;
    }
    if(ui.receipt){
        text(9,6,301,ui.transfer.receive?tr("File received"):tr("File sent"),false,KIT_YELLOW);
        lv_obj_t *file=netui_text(ui.root,9,42,302,ui.path,false,KIT_PAPER);
        lv_label_set_long_mode(file,LV_LABEL_LONG_DOT);
        char detail[56];
        snprintf(detail,sizeof(detail),tr("%lu bytes / CRC %08lx"),(unsigned long)ui.transfer.bytes,
                 (unsigned long)ui.transfer.crc);
        text(9,81,300,detail,true,KIT_MUTED);
        button(9,154,303,40,tr("Done"),DISMISS_RECEIPT,KIT_ROYAL);
        return;
    }
    if (ui.transfer.active) {
        char line[96];
        snprintf(line, sizeof(line), tr("Join %s"), ui.wifi.ap_name);
        kit_fitted(ui.root, 9, 2, 303, line, KIT_BODY, KIT_PAPER);
        button(9, 26, 138, 35, ui.reveal ? tr("Hide key") : tr("Wi-Fi key"), REVEAL, KIT_PANEL);
        if (ui.reveal)
            kit_fitted(ui.root, 155, 34, 156, ui.wifi.ap_password, KIT_BODY, KIT_YELLOW);
        text(9, 69, 300, tr("Open in your phone browser"), true, KIT_MUTED);
        snprintf(line, sizeof(line), "http://%s:8080", ui.wifi.ip);
        kit_fitted(ui.root, 9, 81, 301, line, KIT_BODY, KIT_PAPER);
        snprintf(line, sizeof(line), tr("Pairing code  %s"), ui.transfer.code);
        kit_fitted(ui.root, 9, 108, 302, line, KIT_BODY, KIT_YELLOW);
        kit_fitted(ui.root, 9, 132, 302, tr(ui.transfer.status), KIT_SMALL, KIT_PAPER);
        kit_fitted(ui.root, 9, 145, 302, ui.path, KIT_SMALL, KIT_MUTED);
        ui.phone_time = netui_text(ui.root, 9, 166, 156, "", false, KIT_MUTED);
        phone_time();
        button(170, 159, 142, 36, tr("End session"), END, KIT_PANEL);
        return;
    }
    if (ui.wifi.state != WF_AP) {
        text(9, 7, 302, tr("Private hotspot"), false, KIT_PAPER);
        const bool can_start=ui.wifi.state==WF_OFF || ui.wifi.state==WF_IDLE;
        if (!can_start) {
            text(9, 49, 300, tr(ui.message[0] ? ui.message : wf_state_name(ui.wifi.state)), false, KIT_YELLOW);
            text(9, 85, 300, tr("Disconnect from your network in Wi-Fi first."), true, KIT_MUTED);
            button(9, 155, 303, 39, tr("Wi-Fi Manager"), WIFI_SETUP, KIT_ROYAL);
            return;
        }
        lv_obj_t *name=netui_text(ui.root,9,37,297,
            ui.has_selection && !ui.receive?ui.path:tr("Choose a file to send or start the hotspot."),true,KIT_MUTED);
        lv_label_set_long_mode(name,LV_LABEL_LONG_DOT);
        button(9,59,303,36,ui.has_selection && !ui.receive?tr("Change file"):tr("Pick file"),PICK_BEFORE_AP,KIT_PANEL);
        text(9, 99, 300, tr(ui.message[0] ? ui.message : wf_state_name(ui.wifi.state)), true,
             KIT_YELLOW);
        if (ui.wifi.state == WF_OFF)
            button(9, 115, 303, 35, tr("Phone transfer test"), START_PHONE, KIT_PANEL);
        button(9, 155, 95, 39, "Wi-Fi", WIFI_SETUP, KIT_PANEL);
        button(111,155,201,39,ui.share_on_ready?tr("Starting..."):ui.has_selection && !ui.receive?tr("Share selected file"):tr("Start hotspot"), ENABLE_AP, KIT_ROYAL);
        return;
    }
    button(9, 0, 149, 36, tr("Send to phone"), SEND_FILE, ui.receive ? KIT_PANEL : KIT_ROYAL);
    button(164, 0, 148, 36, tr("Receive here"), RECEIVE_FILE, ui.receive ? KIT_ROYAL : KIT_PANEL);
    button(9, 67, 145, 35, ui.receive ? tr("Pick folder") : tr("Pick file"), PICK, KIT_PANEL);
    lv_obj_t *selected_path=netui_text(ui.root,9, 45, 300,
         ui.has_selection ? (ui.path[0] ? ui.path : tr("Selected folder"))
                          : tr("Choose a file or destination folder."),
         true, KIT_PAPER);
    lv_label_set_long_mode(selected_path,LV_LABEL_LONG_DOT);
    if (ui.receive && ui.has_selection)
        button(162, 67, 150, 35, tr("File name"), EDIT_NAME, KIT_PANEL);
    else
        button(162, 67, 150, 35, tr("Stop hotspot"), STOP_AP, KIT_PANEL);
    text(9, 113, 300,
         ui.message[0]           ? tr(ui.message)
         : ui.transfer.status[0] ? tr(ui.transfer.status)
                                 : tr("3 minutes / 4 MiB limit / no overwrite"),
         true, KIT_YELLOW);
    text(9, 132, 300, ui.wifi.ap_name, true, KIT_MUTED);
    button(9, 154, 303, 40, ui.transfer.working ? tr("Preparing session") : ui.has_selection ? tr("Start paired session") :
           ui.receive ? tr("Choose destination folder") : tr("Choose file to send"),
           ui.has_selection ? START : PICK, KIT_ROYAL);
}
static void draw(void)
{
    if (!ui.root || ui.picking || ui.editing || ui.in_wifi)
        return;
    ui.phone_time = NULL;
    kit_begin(ui.root, (uint32_t)ui.id << 16 | (uint32_t)ui.panel);
    if(ui.panel)settings_panel();
    else if (ui.id == 72)
        check_page();
    else if (ui.id == 76)
        files_page();
    else
        clock_page();
    kit_end(ui.root);
}
static void start_file_session(bool receive)
{
    ui.reveal = false;
    ui.user_session = transfer_start(receive, ui.volume, ui.generation, ui.path);
    status(ui.user_session ? "" : N_("Could not start sharing"));
}

static void poll(lv_timer_t *t)
{
    (void)t;
    uint32_t old_net = ui.result.revision, old_wifi = ui.wifi.revision,
             old_share = ui.transfer.revision;
    bool was_compared = ui.result.compared;
    unsigned left = ui.transfer.left;
    phone_view_t old_phone = ui.phone;
    net_phone_read(&ui.phone);
    net_read(&ui.result);
    wf_read(&ui.wifi);
    transfer_read(&ui.transfer);
    if(ui.share_on_ready && ui.wifi.state==WF_AP && ui.wifi.ip[0]){
        ui.share_on_ready=false;
        start_file_session(false);
        transfer_read(&ui.transfer);
        draw();
    } else if(ui.share_on_ready && lv_tick_elaps(ui.requested_at)>10000){
        ui.share_on_ready=false;
        status(N_("Hotspot unavailable. Try again."));draw();
    }
    if(ui.user_session && ui.transfer.completed){
        ui.user_session=false;ui.receipt=true;
        transfer_end();draw();
    } else if(ui.user_session && !ui.transfer.working){
        ui.user_session=false;
    }
    if (ui.id == 76 && old_phone.phase != ui.phone.phase &&
        (ui.phone.phase == PHONE_DOWNLOAD || ui.phone.phase == PHONE_PASSED || ui.phone.phase == PHONE_FAILED))
        lv_display_trigger_activity(NULL);
    if (old_net != ui.result.revision || was_compared != ui.result.compared || old_wifi != ui.wifi.revision ||
        old_share != ui.transfer.revision || old_phone.phase != ui.phone.phase ||
        old_phone.serial != ui.phone.serial || old_phone.joined != ui.phone.joined ||
        old_phone.page_opened != ui.phone.page_opened)
        draw();
    else if (left != ui.transfer.left) {
        if (ui.phone_time)
            phone_time();
        else
            draw();
    }
}
static void changed(unsigned which, void *user)
{
    (void)which;
    (void)user;
    if (ui.root) poll(NULL);
}
static void picked(unsigned volume, uint32_t gen, const char *relative)
{
    ui.picking = false;
    if (!ui.root)
        return;
    if (!relative) {
        draw();
        return;
    }
    if(ui.pick_send)ui.receive=false;
    ui.volume = volume;
    ui.generation = gen;
    snprintf(ui.base, sizeof(ui.base), "%s", relative);
    if (ui.receive)
        ui.has_selection = files_join(ui.path, sizeof(ui.path), ui.base, ui.filename);
    else {
        snprintf(ui.path, sizeof(ui.path), "%s", relative);
        ui.has_selection = true;
    }
    status("");
    draw();
}
static bool parse_zone(const char *s, int *minutes)
{
    if (*s!='+' && *s!='-') return false;
    if (strlen(s)!=6 || s[3]!=':') return false;
    for (size_t i=1;i<6;i++) {
        if (i!=3 && (s[i]<'0' || s[i]>'9')) return false;
    }
    int min=(s[4]-'0')*10+s[5]-'0';
    int total=((s[1]-'0')*10+s[2]-'0')*60+min;
    if (*s=='-') total=-total;
    if (min>=60 || total < -720 || total>840) return false;
    *minutes=total;
    return true;
}
static void edited(const char *s, void *context)
{
    (void)context;
    const char *wrong = NULL;
    if (s && ui.edit == EDIT_HOST) {
        if (net_host_valid(s)) {
            char *target = ui.id == 72 ? prefs.https : prefs.ntp;
            snprintf(target, 128, "%s", s);
            net_close();
            net_clear_results();
            net_read(&ui.result);
            status(netui_save("prefs_v1", &prefs, sizeof(prefs)) ? "" : N_("Preferences not saved"));
        } else
            wrong = N_("Host name only");
    } else if (s && ui.edit == ZONE) {
        int offset;
        if (parse_zone(s,&offset)) {
            prefs.zone = offset;
            net_close();
            net_clear_results();
            net_read(&ui.result);
            status(netui_save("prefs_v1", &prefs, sizeof(prefs)) ? N_("Time zone saved")
                                                                 : N_("Preferences not saved"));
        } else
            wrong = N_("Example +05:00");
    } else if (s && ui.edit == EDIT_NAME) {
        if (files_join(ui.path, sizeof(ui.path), ui.base, s)) {
            snprintf(ui.filename, sizeof(ui.filename), "%s", s);
            ui.has_selection = true;
            status("");
        } else
            wrong = N_("Use a filename only");
    }
    if (wrong) {
        /* The keyboard stays open with what was typed. */
        keyboard_message(wrong);
        return;
    }
    ui.editing = false;
    draw();
}
static void edit(int id, const char *label, const char *value, int len)
{
    ui.edit = id;
    ui.editing = true;
    lv_obj_clean(ui.root);
    keyboard_open(ui.root, &(keyboard_t){.title = label, .value = value, .limit = (size_t)len, .done = edited,
                  .kind = id == EDIT_HOST ? KEYS_URL : id == ZONE ? KEYS_OFFSET : KEYS_TEXT});
}
static void wifi_done(void)
{
    ui.in_wifi = false;
    wf_read(&ui.wifi);
    net_read(&ui.result);
    status("");
    draw();
}
static void action(int id)
{
    if(id==LINK_DETAILS || id==ZONE_PRESETS){
        ui.panel=id; draw();return;
    }
    if(id==CLOSE_PANEL){ui.panel=0;draw();return;}
    if(ui.panel==ZONE_PRESETS && id>=ZONE_FIRST && id<ZONE_FIRST+(int)(sizeof(zone_offsets)/sizeof(zone_offsets[0]))){
        int v=zone_offsets[id-ZONE_FIRST];
        char zone[20];snprintf(zone,sizeof(zone),"%c%02d:%02d",v<0?'-':'+',abs(v)/60,abs(v)%60);
        ui.panel=0;ui.edit=ZONE;edited(zone, NULL);return;
    }
    if(id==DISMISS_RECEIPT){
        ui.receipt=false;ui.has_selection=false;ui.path[0]=0;status("");draw();return;
    }
    if(id==STOP_PHONE){net_phone_end();return;}
    if (id == START_PHONE) {
        if(ui.share_on_ready)return;
        ui.user_session=false;
        char result[96] = N_("Could not start phone test");
        bool started = net_phone_begin(result, sizeof(result));
        status(started ? "" : result);
        net_phone_read(&ui.phone);
        draw();
        return;
    }
    if (id == DISMISS_PHONE) {
        dismissed_phone = ui.phone.serial;
        status("");
        draw();
        return;
    }
    if (id == WIFI_SETUP) {
        if(ui.share_on_ready)return;
        ui.owned_hotspot = false;
        ui.in_wifi = true;
        lv_obj_clean(ui.root);
        wifi_app_open_return(ui.root, wifi_done);
        return;
    }
    if (id == EDIT_HOST) {
        edit(id, tr("Hostname"), ui.id == 72 ? prefs.https : prefs.ntp, 125);
        return;
    }
    if (id == ZONE) {
        char zone[24];
        timezone(zone);
        edit(id, tr("UTC offset (+HH:MM)"),zone+3,6);
        return;
    }
    if (id == EDIT_NAME) {
        edit(id, tr("Incoming filename"), ui.filename, 66);
        return;
    }
    if (id == RUN || id == APPLY) {
        const char *host = ui.id == 72 ? prefs.https : prefs.ntp;
        if (!net_host_valid(host)) {
            edit(EDIT_HOST, tr("HTTPS hostname"), host, 125);
            return;
        }
        if (!ui.result.busy) {
            status("");
            if (!net_run(id == APPLY   ? NET_APPLY
                         : ui.id == 72 ? NET_CHECK
                                       : NET_COMPARE,
                         host, prefs.zone))
                status(N_("Request busy / try again"));
        }
    } else if (id == SEND_FILE || id == RECEIVE_FILE) {
        if (ui.receive == (id == RECEIVE_FILE)) return;
        ui.receive = id == RECEIVE_FILE;
        ui.has_selection = false;
        ui.path[0] = 0;
        status("");
    } else if (id == PICK || id == PICK_BEFORE_AP) {
        if(ui.share_on_ready)return;
        ui.pick_send=id==PICK_BEFORE_AP;
        ui.picking = true;
        files_app_pick(ui.root, !ui.pick_send && ui.receive, picked);
        return;
    } else if (id == ENABLE_AP) {
        if (ui.wifi.state == WF_OFF || ui.wifi.state == WF_IDLE) {
            if(ui.share_on_ready)return;
            wf_request_t request = {.type = WF_START_AP};
            ui.owned_hotspot = wf_submit(&request);
            ui.share_on_ready=ui.owned_hotspot && ui.has_selection && !ui.receive;
            ui.requested_at=lv_tick_get();
            status(ui.owned_hotspot ? N_("Starting private hotspot") : N_("Radio busy"));
        } else
            status(N_("Disconnect the station in Wi-Fi first."));
    } else if (id == STOP_AP) {
        wf_request_t request = {.type = WF_DISABLE};
        if (wf_submit(&request)) {
            ui.owned_hotspot = false;
            status(N_("Stopping hotspot"));
        }
    } else if (id == START) {
        if (!ui.has_selection)
            status(ui.receive ? N_("Pick a destination folder first.") : N_("Pick a file first."));
        else if (!ui.transfer.working) {
            start_file_session(ui.receive);
        }
    } else if (id == END) {
        transfer_end();
        status(N_("Ending session"));
    } else if (id == REVEAL)
        ui.reveal = !ui.reveal;
    draw();
}
bool network_tools_available(unsigned id)
{
    return id == 72 || id == 76 || id == 80;
}
static void deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) == ui.root) {
        ui.root = NULL;
        network_tools_close();
    }
}
void network_tools_open(unsigned id, lv_obj_t *parent)
{
    network_tools_close();
    if (!network_tools_available(id))
        return;
    static bool loaded;
    if (!loaded) {
        netui_load("prefs_v1", &prefs, sizeof(prefs));
        prefs.https[127] = prefs.ntp[127] = 0;
        if (!net_host_valid(prefs.ntp))
            strcpy(prefs.ntp, "pool.ntp.org");
        if (!net_host_valid(prefs.https))
            strcpy(prefs.https,"example.org");
        if (prefs.zone < -720 || prefs.zone > 840)
            prefs.zone = INITIAL_ZONE;
        loaded = true;
    }
    ui.id = id;
    strcpy(ui.filename, "INBOX.BIN");
    ui.root = netui_box(parent, 0, 0, 320, 200, KIT_INK);
    lv_obj_add_event_cb(ui.root, deleted, LV_EVENT_DELETE, NULL);
    wf_read(&ui.wifi);
    net_read(&ui.result);
    transfer_read(&ui.transfer);
    net_phone_read(&ui.phone);
    draw();
    /* Services say when they changed; the timer only moves the countdowns. */
    events_watch(EVENT_WIFI | EVENT_NETWORK, changed, NULL);
    ui.timer = lv_timer_create(poll, 1000, NULL);
}
bool network_tools_back(void)
{
    if (ui.in_wifi) return wifi_app_back();
    if(ui.receipt){action(DISMISS_RECEIPT);return true;}
    if(ui.panel){ui.panel=0;draw();return true;}
    if (ui.editing) {
        edited(NULL, NULL);
        return true;
    }
    if (ui.picking) {
        files_app_back();
        return true;
    }
    return false;
}
void network_tools_close(void)
{
    if (ui.id == 76) {
        net_phone_end();
        transfer_end();
        if (ui.owned_hotspot) {
            wf_request_t request = {.type = WF_DISABLE};
            wf_submit(&request);
        }
    }
    if (ui.id == 72 || ui.id == 80)
        net_close();
    events_unwatch(changed, NULL);
    if (ui.timer)
        lv_timer_delete(ui.timer);
    if (ui.picking)
        files_app_close();
    if (ui.in_wifi)
        wifi_app_close();
    if (ui.root) {
        lv_obj_remove_event_cb(ui.root, deleted);
        lv_obj_delete(ui.root);
    }
    wf_wipe(&ui, sizeof(ui));
}
bool network_tools_selftest(char *out, size_t cap)
{
    uint8_t p[48] = {0}, cookie[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    p[0] = 0x24;
    p[1] = 1;
    memcpy(p + 24, cookie, 8);
    p[40] = 0xed;
    p[41] = 0x54;
    p[42] = 0x80;
    p[43] = 0x80;
    int64_t utc;
    int offset;
    bool ok = parse_zone("+05:45",&offset) && offset==345 && parse_zone("-03:30",&offset) && offset==-210 && !parse_zone("+14:01",&offset) && !parse_zone("+04:60",&offset) && net_host_valid("clock.example.test") && !net_host_valid("user@host") &&
              !net_host_valid("a..b") && net_clock_packet(p, 48, cookie, &utc) &&
              utc > 1600000000000000LL && transfer_selftest();
    p[24] ^= 1;
    ok = ok && !net_clock_packet(p, 48, cookie, &utc);
    snprintf(out, cap, "Hostname, NTP origin, CRC32 and path checks %s", ok ? "passed" : "failed");
    return ok;
}

static void host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)launch;
    network_tools_open(id, content);
}
const app_host_t network_tools_host = {.serves = network_tools_available, .open = host_open, .close = network_tools_close, .back = network_tools_back};
