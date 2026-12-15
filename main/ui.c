#include "ui.h"
#include "standby.h"
#include "lang.h"
#include "cat.h"
#include "netupdate.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "settings.h"
#include "update.h"
#include <stdlib.h>
#endif
#include "lock.h"
#include "worker.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#include "toast.h"
#include "events.h"
#include "header.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "app_list.h"
#include "apps.h"
#include "kit.h"
#include "app_icons.h"
#include "library.h"
#include "os_stage.h"
#include "status_icons.h"
#if DAYLIGHT_STAGE >= 4
#include "home_launcher.h"
#include "home_scene.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "round.h"
#endif
#include "cat_dock_icons.h"
#include "arcade.h"
#include "hatch.h"
#include "cat_look.h"
#include "visits.h"
#define V(en,ru) (lang()==LANG_RUSSIAN?(ru):(en))
#include "programs.h"
#include "voice_shortcut_app.h"
#endif
#include "pixel_font.h"
#include "touch_input.h"
#include "keyboard.h"
#ifdef ESP_PLATFORM
#include "sd_card.h"
#endif

static const lv_font_t *const small_font = KIT_SMALL;
static const lv_font_t *const body_font = &day_pixel_body;
static const lv_font_t *const title_font = &day_pixel_title;
static const lv_font_t *const value_font = &day_pixel_clock;

typedef enum { HOME, FOCUS, NOTES, CLOCK, ALARM, SETTINGS, LIBRARY, PROGRAM
#if DAYLIGHT_STAGE >= 4
    , ARCADE
#endif
} page_t;
typedef enum {
    ART_HORIZON, ART_TIMER, ART_WAVE, ART_LOGO, ART_BELL, ART_GLINT, ART_CHEVRON
} art_t;

/* Navigation is a UI concern. All actions below NAV_HOME belong to model.h. */
enum {
    NAV_HOME = 100, NAV_FOCUS, NAV_NOTES, NAV_CLOCK, NAV_SETTINGS,
    NAV_SUGGESTION, NAV_ALARM, NAV_CONFIRM_DELETE, NAV_DELETE, NAV_KEEP, NAV_BACK,
    NAV_SYSTEM, NAV_SWITCHER, NAV_RESTART, NAV_POWER_OFF, NAV_CANCEL_POWER, NAV_CONFIRM_POWER, NAV_LIBRARY, NAV_ALARM_ALTERNATE, NAV_TYPE_TIME,
    NAV_TIME_CANCEL, NAV_TIME_APPLY, NAV_TIME_DELETE, NAV_KEEP_EDITS, NAV_DISCARD_EDITS,
    NAV_RECENT, NAV_RECENT_FIRST, NAV_RECENT_LAST = NAV_RECENT_FIRST + 3, NAV_DIGIT_0, NAV_CLOCK_SYNC = NAV_DIGIT_0 + 10, NAV_BRIGHT_LEVELS, NAV_BRIGHT_CANCEL, NAV_BRIGHT_20,
    NAV_BRIGHT_100 = NAV_BRIGHT_20 + 4, NAV_RADIO, NAV_PIN, NAV_LOCK,
    NAV_LANGUAGE, NAV_CAT, NAV_CAT_ON, NAV_CAT_NEEDS, NAV_CAT_SOUNDS, NAV_CAT_COAT, NAV_CAT_NAME,
#if DAYLIGHT_STAGE >= 4
    NAV_VISITS, NAV_VISIT_NOW, NAV_INVITE, NAV_VISIT_SWITCH, NAV_UNLINK, NAV_UNLINK_YES,
#endif
    NAV_UPDATE, NAV_UPDATE_CHECK, NAV_UPDATE_INSTALL, NAV_UPDATE_CANCEL, NAV_UPDATE_LATER, NAV_UPDATE_NOW,
    NAV_STANDBY, NAV_SLEEP_UNTIL_ALARM,
    NAV_DOCK_FIRST, NAV_DOCK_LAST = NAV_DOCK_FIRST + 4, NAV_SIDE_BUTTON, NAV_ALARM_SOUND, NAV_ALARM_SOUND_BACK,
    NAV_REPEAT_MENU, NAV_CHOICE_BACK, NAV_PICK_ENGLISH, NAV_PICK_RUSSIAN, NAV_PICK_DAILY, NAV_PICK_WEEKDAYS, NAV_PICK_WEEKENDS
};

/* The pages the shell draws itself, by Library number. Every other app
   comes from the registry in apps.c. */
static const struct { uint8_t id; page_t page; int nav; } shell_pages[] = {
    {1, HOME, NAV_HOME}, {2, SETTINGS, NAV_SETTINGS}, {11, CLOCK, NAV_CLOCK},
    {12, ALARM, NAV_ALARM}, {13, FOCUS, NAV_FOCUS}, {51, NOTES, NAV_NOTES},
};
enum { SHELL_PAGES = sizeof(shell_pages) / sizeof(shell_pages[0]), APP_FINDER = 3, CLOCK_SYNC = 80 };
/* An app waiting out of sight is closed when less internal memory than this is free. */
enum { KEPT_NEEDS_KB = 48 };
/* Home's status block is 139 wide; its text ends in line with the clock panel beneath. */
enum { HOME_STATUS_X = 173 };

static struct {
    page_t page, app_origin, sync_origin;
    bool from_finder;
    lv_obj_t *controls, *drawer, *volume, *volume_down, *volume_up, *controls_caption;
    bool drawer_beneath_controls, show_recent, qualifying;
    uint8_t recent[4];

    unsigned active_id, mounted_id;
#if DAYLIGHT_STAGE >= 4
    int game;
    bool visits, unlink, invite_visible;
    lv_obj_t *care_tile[6], *care_icon[6], *care_label[6];
#endif
    const app_host_t *mounted;
    /* The mounted app's page, and the app left for Home that is kept out of sight. */
    lv_obj_t *content;
    struct { lv_obj_t *content; unsigned id; const app_host_t *host; } kept;
    bool going_home;
    lv_obj_t *screen, *clock, *tag, *value, *secondary, *caption, *art, *extra;
    lv_obj_t *primary, *primary_text, *alternate, *alternate_text, *presets[3];
    lv_obj_t *alarm_overlay, *delete_overlay, *previous, *next, *delete_button, *edge_mark;
    lv_obj_t *memo_storage, *memo_storage_text, *memo_track, *memo_meter;
    unsigned memo_meter_width;
    bool memo_meter_clipping;
    lv_obj_t *power_readout, *power_detail, *status, *radio_zone, *glint, *power_overlay;
    lv_obj_t *scene; /* the scenic Home's landscape */
    bool horizon;    /* and whether its page is there */
    lv_obj_t *status_zone;
    action_t pending_power;
    view_t view;
    int artwork_state;
    int status_x, glint_phase;
    uint32_t glint_tick;
    bool loaded, awaiting_clock_save, power_wide;
    bool cat_page; /* Settings is showing its Cat page */
    bool update_page, standby_page;
    int offer;        /* automatic update check: one of OFFER_... */
    lv_obj_t *offer_overlay;
    bool restart_when_ready; /* Update now was chosen: the new firmware starts once it has arrived */
    int update_state;
    lv_obj_t *update_title, *update_detail, *update_bar, *awake_value;
    lv_obj_t *alarm_repeat_text, *alarm_sound_text, *desk_value, *standby_message;
    lv_obj_t *alarm_sound_panel, *alarm_sound_choices[ALARM_VOLUME_LEVELS];
    lv_obj_t *settings_list, *choice_panel;
    lv_obj_t *focus_progress, *focus_progress_fill, *focus_progress_text;
    int32_t settings_scroll;
    uint32_t focus_reset_tick;
    bool reset_armed, time_edited;
    int discard_route;
    lv_obj_t *discard_overlay, *brightness_panel, *latest;
    lv_obj_t *time_pad, *typed, *digits[10], *apply_time, *erase_time;
    char input_digits[4];
    unsigned digit_count;
    void (*dispatch)(action_t);
} ui;

static void paint_page(void);
static void open_drawer(void);
static void draw_drawer(void);
static void resume_or_open(unsigned id);
#if DAYLIGHT_STAGE >= 4
static void open_docked(int place);
#endif
static void close_drawer(void);
static void close_controls(void);
static void open_controls(void);
static void controls_values(void);
static void open_time_pad(void);
static void time_pad_values(void);
static bool valid_digit(unsigned digit);
static bool back_in_program(void);
static void render_values(void);
enum { OFFER_WAITS, OFFER_ASKED, OFFER_FOUND, OFFER_OVER };
#ifdef CONFIG_DAYLIGHT_EMODOT
enum { UPDATE_INTERVAL_S = 6 * 60 * 60 };
typedef struct { uint32_t build, until; } reminder_t;
static struct {
    uint32_t next_check, offered, remind_at;
    bool online, retry, reminder_loaded, save_when_set;
    reminder_t later;
} checks;
static void postpone_update(void);
#endif
static bool update_power_ok(void)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    return ui.view.power.source == POWER_USB || ui.view.power.source == POWER_EXTERNAL ||
           ui.view.power.battery_pct >= 30;
#else
    return ui.view.power.source != POWER_BATTERY || ui.view.power.battery_pct >= 30;
#endif
}
static void confirm_delete(void);
static void brightness_levels(void);
static void alarm_sound_levels(void);
static void open_choice(bool language);
static const char *const repeat_names[] = {N_("Every day"), N_("Weekdays"), N_("Weekends")};
static void confirm_power(action_t action);
static void confirm_discard(int route);
static void ask_pin(void);
static void ask_cat_name(void);

static lv_color_t colour(int rgb)
{
    return lv_color_hex((uint32_t)rgb);
}

/* The shell draws with the kit. bevel gives a box the raised edge of a control. */
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int width, int height,
                     int background, int bevel)
{
    lv_obj_t *obj = kit_box(parent, x, y, width, height, background);
    if(bevel && background != KIT_INK) kit_bevel(obj);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, const char *text,
                       const lv_font_t *font, int ink)
{
    return kit_label(parent, x, y, text, font, ink);
}

static lv_obj_t *centred(lv_obj_t *parent, const char *text, const lv_font_t *font, int ink)
{
    lv_obj_t *obj = label(parent, 0, 0, text, font, ink);
    lv_obj_center(obj);
    return obj;
}

static void text_if_changed(lv_obj_t *obj, const char *text)
{
    if(strcmp(lv_label_get_text(obj), text) != 0) lv_label_set_text(obj, text);
}

static int text_wide(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static bool alarm_edited(const view_t *v)
{
    return v->edit_hour != v->alarm_hour || v->edit_minute != v->alarm_minute ||
           v->edit_repeat != v->alarm_repeat;
}

static void activate(int id)
{
    if(ui.view.alarm_ringing && id != ACT_ALARM_DISMISS) return;
    /* Behind the lock screen only a ringing alarm can be answered. */
    if(lock_locked() && id != ACT_ALARM_DISMISS) return;
    const bool side_button = id == NAV_SIDE_BUTTON;
    if(side_button) id = NAV_BACK;
    if(id == NAV_BACK) {
        if(ui.offer_overlay) id = NAV_UPDATE_LATER;
        else if(ui.discard_overlay) id = NAV_KEEP_EDITS;
        else if(ui.power_overlay) id = NAV_CANCEL_POWER;
        else if(ui.delete_overlay) id = NAV_KEEP;
        else if(keyboard_cancel()) return;
        else if(!ui.controls && !ui.drawer) {
            if(ui.choice_panel) id = NAV_CHOICE_BACK;
            else if(ui.time_pad) id = NAV_TIME_CANCEL;
            else if(ui.brightness_panel) id = NAV_BRIGHT_CANCEL;
            else if(ui.alarm_sound_panel) id = NAV_ALARM_SOUND_BACK;
        }
    }
    if (id == ACT_FOCUS_TOGGLE && ui.reset_armed && lv_tick_elaps(ui.focus_reset_tick) < 4000) {
        ui.reset_armed = false;
        render_values();
        return;
    }
    if(id == ACT_FOCUS_RESET && (ui.view.focus_state == FOCUS_RUNNING || ui.view.focus_state == FOCUS_PAUSED)) {
        if(!ui.reset_armed || lv_tick_elaps(ui.focus_reset_tick) >= 4000) {
            ui.reset_armed = true;
            ui.focus_reset_tick = lv_tick_get();
            render_values();
            return;
        }
    }
    ui.reset_armed = false;
    if(ui.time_pad && !ui.controls && !ui.drawer) {
        if(id >= NAV_DIGIT_0 && id < NAV_DIGIT_0 + 10) {
            unsigned digit = (unsigned)(id - NAV_DIGIT_0);
            if(valid_digit(digit)) ui.input_digits[ui.digit_count++] = (char)('0' + digit);
        } else if(id == NAV_TIME_DELETE) {
            if(ui.digit_count) --ui.digit_count;
        } else if(id == NAV_TIME_CANCEL || id == NAV_TIME_APPLY) {
            if(id == NAV_TIME_APPLY) {
                if(ui.digit_count != 4) return;
                unsigned hour = (ui.input_digits[0] - '0') * 10 + ui.input_digits[1] - '0';
                unsigned minute = (ui.input_digits[2] - '0') * 10 + ui.input_digits[3] - '0';
                ui.awaiting_clock_save = false;
                ui.time_edited = true;
                ui.dispatch((action_t)(ACT_EDIT_TIME_FIRST + hour * 60 + minute));
            }
            lv_obj_delete(ui.time_pad);
            ui.time_pad = NULL;
            return;
        } else if(id != ACT_ALARM_DISMISS) return;
        if(id != ACT_ALARM_DISMISS) {
            time_pad_values();
            return;
        }
    }
    if (id >= NAV_BRIGHT_20 && id <= NAV_BRIGHT_100) {
        ui.dispatch((action_t)(ACT_BRIGHT_SET_20 + id - NAV_BRIGHT_20));
        id = NAV_BRIGHT_CANCEL;
    }
    if(id < NAV_HOME) {
        if((id == ACT_MEMO_RECORD && ui.view.memo_state == MEMO_RECORDING) ||
           (id == ACT_MEMO_PLAY && ui.view.memo_state == MEMO_PLAYING)) id = ACT_MEMO_STOP;
        if(id == ACT_HOUR_DOWN || id == ACT_HOUR_UP || id == ACT_MIN_DOWN || id == ACT_MIN_UP || id == ACT_ALARM_REPEAT)
            ui.time_edited = true;
        if(id == ACT_ALARM_SAVE || id == ACT_ALARM_EDIT) ui.time_edited = false;
        if(ui.page == CLOCK && id != ACT_VOLUME_DOWN && id != ACT_VOLUME_UP)
            ui.awaiting_clock_save = id == ACT_CLOCK_SAVE;
        ui.dispatch((action_t)id);
        return;
    }
    if(id == NAV_CONFIRM_DELETE) {
        if(ui.view.has_memo && ui.view.memo_state == MEMO_IDLE) confirm_delete();
        return;
    }
    if(id == NAV_KEEP || id == NAV_DELETE) {
        if(ui.delete_overlay) {
            lv_obj_delete(ui.delete_overlay);
            ui.delete_overlay = NULL;
            if(id == NAV_DELETE) ui.dispatch(ACT_MEMO_DELETE);
        }
        return;
    }
    if(id == NAV_KEEP_EDITS || id == NAV_DISCARD_EDITS) {
        if(!ui.discard_overlay) return;
        lv_obj_delete(ui.discard_overlay);
        ui.discard_overlay = NULL;
        if(id == NAV_KEEP_EDITS) return;
        ui.time_edited = false;
        id = ui.discard_route;
    } else if(!ui.controls && !ui.drawer && !ui.discard_overlay && ui.time_edited &&
              (ui.page == CLOCK || ui.page == ALARM) &&
              (id == NAV_BACK || id == NAV_CLOCK || id == NAV_ALARM || id == NAV_CLOCK_SYNC)) {
        confirm_discard(id);
        return;
    }
    if(id >= NAV_RECENT_FIRST && id <= NAV_RECENT_LAST) {
        resume_or_open(ui.recent[id - NAV_RECENT_FIRST]);
        return;
    }
    switch(id) {
        case NAV_RECENT:
            ui.show_recent = !ui.show_recent;
            draw_drawer();
            return;
        case NAV_TYPE_TIME: open_time_pad(); return;
        case NAV_BRIGHT_LEVELS: brightness_levels(); return;
        case NAV_ALARM_SOUND: alarm_sound_levels(); return;
        case NAV_ALARM_SOUND_BACK:
            if (ui.alarm_sound_panel) lv_obj_delete(ui.alarm_sound_panel);
            ui.alarm_sound_panel = NULL;
            return;
        case NAV_PIN: ask_pin(); return;
        case NAV_CAT:
#if DAYLIGHT_STAGE >= 4
            ui.visits=ui.unlink=false;
#endif
            ui.cat_page=true;
            break;
        case NAV_STANDBY: ui.standby_page = true; break;
        case NAV_SLEEP_UNTIL_ALARM: confirm_power(ACT_SLEEP_UNTIL_ALARM); return;
        case NAV_REPEAT_MENU: open_choice(false); return;
        case NAV_LANGUAGE: open_choice(true); return;
        case NAV_CHOICE_BACK:
            if (ui.choice_panel) lv_obj_delete(ui.choice_panel);
            ui.choice_panel = NULL;
            return;
        case NAV_PICK_DAILY: case NAV_PICK_WEEKDAYS: case NAV_PICK_WEEKENDS:
            if (!ui.choice_panel) return;
            lv_obj_delete(ui.choice_panel);
            ui.choice_panel = NULL;
            ui.time_edited = ui.view.edit_hour != ui.view.alarm_hour || ui.view.edit_minute != ui.view.alarm_minute ||
                             id - NAV_PICK_DAILY != ui.view.alarm_repeat;
            ui.dispatch((action_t)(ACT_REPEAT_DAILY + id - NAV_PICK_DAILY));
            return;
        case NAV_PICK_ENGLISH: case NAV_PICK_RUSSIAN:
            if (!ui.choice_panel) return;
            lv_obj_delete(ui.choice_panel);
            ui.choice_panel = NULL;
            lang_set(id == NAV_PICK_RUSSIAN ? LANG_RUSSIAN : LANG_ENGLISH);
            keyboard_letters(lang() == LANG_RUSSIAN);
            break;
        case NAV_UPDATE: ui.update_page = true; break;
        case NAV_UPDATE_CHECK:
#ifdef CONFIG_DAYLIGHT_EMODOT
            if(netupdate_check()) {
                ui.offer = OFFER_OVER; /* Settings already shows the result. */
                checks.next_check = ui.view.uptime_seconds + UPDATE_INTERVAL_S;
                checks.retry = false;
            }
#else
            netupdate_check();
#endif
            return;
        case NAV_UPDATE_INSTALL:
            netupdate_install(update_power_ok());
            return;
        case NAV_UPDATE_CANCEL: netupdate_cancel(); return;
        case NAV_UPDATE_LATER:
        case NAV_UPDATE_NOW:
            if(!ui.offer_overlay) return;
            lv_obj_delete(ui.offer_overlay);
            ui.offer_overlay = NULL;
            ui.offer = OFFER_OVER;
            if(id == NAV_UPDATE_LATER) {
#ifdef CONFIG_DAYLIGHT_EMODOT
                postpone_update();
#endif
                return;
            }
            /* The Update page shows how it goes, and why not if it does not start. */
            ui.restart_when_ready = netupdate_install(update_power_ok());
            close_drawer();
            close_controls();
            ui.app_origin = HOME;
            ui.page = SETTINGS;
            ui.cat_page = false;
            ui.update_page = true;
            break;
        case NAV_CAT_ON: cat_set_enabled(!cat_enabled()); break;
        case NAV_CAT_NEEDS: cat_set_needs_attention(!cat_needs_attention()); break;
        case NAV_CAT_SOUNDS: cat_set_volume((cat_volume_t)((cat_volume() + 1) % (CAT_NORMAL + 1))); break;
#if DAYLIGHT_STAGE >= 4
        case NAV_VISITS:
            if(!cat_enabled()) { toast_show(TOAST_WARN,V("Turn the cat on first","Сначала включи кота")); return; }
            ui.visits=true;
            ui.unlink=false;
            break;
        case NAV_INVITE:
        case NAV_VISIT_NOW:
            if(id==NAV_INVITE && !visits_available())return;
            if(visits_linked() && !visits_enabled())return;
            if(visits_active() || visits_waiting() || visits_asking() || visits_finding()) {
                toast_show(TOAST_NOTE,V("Visit in progress","Визит уже идёт"));
                return;
            }
            if(ui.page!=HOME) {
                ui.visits=ui.cat_page=false;
                activate(NAV_HOME);
            }
            if(!ui_visits_ready() || !(home_launcher_classic() || home_launcher_scenic())) {
                toast_show(TOAST_WARN,V("Use Scenic or clock Home","Выбери пейзаж или часы"));
                return;
            }
            visits_start(id==NAV_INVITE);
            return;
        case NAV_VISIT_SWITCH: visits_enable(!visits_enabled()); break;
        case NAV_UNLINK: ui.unlink=true; break;
        case NAV_UNLINK_YES: visits_forget(); ui.unlink=false; break;
        case NAV_CAT_COAT: cat_look_editor(ui.screen, paint_page); return;
#else
        case NAV_CAT_COAT: cat_set_coat((cat_coat_t)((cat_coat() + 1) % CAT_COATS)); break;
#endif
        case NAV_CAT_NAME: ask_cat_name(); return;
        case NAV_LOCK:
            close_controls();
            ui_lock();
            return;
        case NAV_BRIGHT_CANCEL:
            if (ui.brightness_panel) lv_obj_delete(ui.brightness_panel);
            ui.brightness_panel = NULL; return;
#if DAYLIGHT_STAGE >= 4
        case NAV_CLOCK_SYNC:
            ui.sync_origin = ui.app_origin;
            resume_or_open(CLOCK_SYNC);
            ui.app_origin = CLOCK;
            return;
#endif
        case NAV_ALARM_ALTERNATE:
            if(alarm_edited(&ui.view)) {
                ui.time_edited = false;
                ui.dispatch(ACT_ALARM_EDIT);
            } else ui.dispatch(ACT_ALARM_TOGGLE);
            return;
        case NAV_SYSTEM: ui_system_controls(); return;
        case NAV_SWITCHER: open_drawer(); return;
#if DAYLIGHT_STAGE >= 4
        case NAV_RADIO: resume_or_open(status_icons_app()); return;
        case NAV_DOCK_FIRST ... NAV_DOCK_LAST: open_docked(id - NAV_DOCK_FIRST); return;
#endif
        case NAV_LIBRARY:
            close_drawer();
            close_controls();
            ui.from_finder = false;
            ui.page = LIBRARY;
            break;
        case NAV_BACK:
            if(ui.drawer && (!ui.controls || lv_obj_get_index(ui.drawer) > lv_obj_get_index(ui.controls))) {
                if(ui.controls && ui.drawer_beneath_controls)
                    lv_obj_move_to_index(ui.controls, -1);
                else close_drawer();
                return;
            }
            if(ui.controls) { close_controls(); return; }
#if DAYLIGHT_STAGE >= 4
            if(ui.page == HOME && home_launcher_back()) return;
#endif
#if DAYLIGHT_STAGE >= 4
            if(cat_look_back()) return;
            if(ui.page==SETTINGS && ui.cat_page && ui.visits) {
                if(ui.unlink) ui.unlink=false;
                else ui.visits=false;
                break;
            }
            if(ui.page == ARCADE && arcade_back()) return;
#endif
            if(ui.page == HOME && side_button) { open_controls(); return; }
            if(ui.page == PROGRAM && back_in_program()) return;
            if(ui.page == PROGRAM && ui.active_id == CLOCK_SYNC && ui.app_origin == CLOCK) {
                ui.app_origin = ui.sync_origin;
                activate(NAV_CLOCK);
                return;
            }
            if(ui.page == LIBRARY) {
                if(library_up()) return;
                ui.app_origin = HOME;
                ui.page = HOME;
                paint_page();
                open_drawer();
                return;
            }
            if(ui.page == SETTINGS && (ui.cat_page || ui.update_page || ui.standby_page)) {
                ui.cat_page = ui.update_page = ui.standby_page = false;
                break;
            }
            if(ui.from_finder) {
                ui.from_finder = false;
                ui.active_id = APP_FINDER;
                ui.page = PROGRAM;
            } else ui.page = ui.app_origin;
            break;
        case NAV_RESTART: confirm_power(ACT_REBOOT); return;
        case NAV_POWER_OFF: confirm_power(ACT_POWER_OFF); return;
        case NAV_CANCEL_POWER:
        case NAV_CONFIRM_POWER:
            if(ui.power_overlay) {
                action_t action = ui.pending_power;
                lv_obj_delete(ui.power_overlay);
                ui.power_overlay = NULL;
                if(id == NAV_CONFIRM_POWER) ui.dispatch(action);
            }
            return;
        case NAV_HOME:
            ui.going_home = ui.page == PROGRAM;
#if DAYLIGHT_STAGE >= 4
            home_launcher_first();
#endif
            close_drawer();
            close_controls();
            ui.from_finder = false;
            ui.app_origin = HOME;
            ui.page = HOME;
            break;
        case NAV_FOCUS: ui.page = FOCUS; break;
        case NAV_NOTES:
            ui.dispatch(ACT_MEMO_REFRESH);
            ui.page = NOTES;
            break;
        case NAV_CLOCK:
            ui.awaiting_clock_save = false;
            ui.dispatch(ACT_CLOCK_EDIT);
            ui.page = CLOCK;
            break;
        case NAV_ALARM:
            ui.dispatch(ACT_ALARM_EDIT);
            ui.page = ALARM;
            break;
        case NAV_SETTINGS:
            if (ui.page != SETTINGS) ui.settings_scroll = 0;
            ui.page = SETTINGS;
            ui.cat_page = ui.update_page = ui.standby_page = false;
            break;
        case NAV_SUGGESTION:
            if(ui.view.focus_state == FOCUS_IDLE) ui.dispatch(ACT_RECOMMENDED);
            ui.page = FOCUS;
            break;
    }
    paint_page();
}

static void button_event(lv_event_t *event)
{
    int id = (int)(intptr_t)lv_event_get_user_data(event);
    activate(id);
}

static void hold_back(lv_event_t *event)
{
    if(!ui_touch_is_stationary(lv_event_get_current_target(event))) return;
    lv_indev_t *input = lv_indev_active();
    if(input) lv_indev_wait_release(input);
    ui_system_controls();
}

static void clickable(lv_obj_t *obj, int id)
{
    kit_on_tap(obj, button_event, (void *)(intptr_t)id);
    if(id == NAV_BACK) lv_obj_add_event_cb(obj, hold_back, LV_EVENT_LONG_PRESSED, NULL);
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, int fill,
                        int ink, const char *text, int id, lv_obj_t **caption)
{
    lv_obj_t *obj = kit_button(parent, x, y, w, h, text, fill, ink, button_event, (void *)(intptr_t)id);
    if(id == NAV_BACK) lv_obj_add_event_cb(obj, hold_back, LV_EVENT_LONG_PRESSED, NULL);
    if(caption) *caption = lv_obj_get_child(obj, 0);
    return obj;
}

static void disabled(lv_obj_t *obj, bool value)
{
    kit_enable(obj, !value);
}

/* Art is drawn in native integer pixels, using contiguous runs per sprite row. */
static void pixels(lv_layer_t *layer, lv_area_t a, int x, int y, int w, int h, int rgb)
{
    kit_fill(layer, &a, x, y, w, h, rgb);
}

static void sprite(lv_layer_t *layer, lv_area_t area, const char *const rows[],
                   int count, int x, int y, int scale)
{
    for(int row = 0; row < count; ) {
        const char *bits = rows[row];
        int repeat = 1;
        while(row + repeat < count && !strcmp(bits, rows[row + repeat])) ++repeat;
        for(int i = 0; bits[i]; ) {
            int end = i + 1;
            while(bits[end] == bits[i]) ++end;
            int rgb;
            switch(bits[i]) {
                case 'W': rgb = KIT_PAPER; break;
                case 'L': rgb = KIT_SKY; break;
                case 'Y': rgb = KIT_YELLOW; break;
                case 'B': rgb = KIT_ROYAL; break;
                case 'D': rgb = KIT_DEEP; break;
                case 'X': rgb = KIT_INK; break;
                default: i = end; continue;
            }
            pixels(layer, area, x+i*scale, y+row*scale, (end-i)*scale, repeat*scale, rgb);
            i = end;
        }
        row += repeat;
    }
}

static void horizon(lv_layer_t *layer, lv_area_t a)
{
    static const char *const sun[] = {
        "...YYYYY...", ".YYYYYYYYY.", ".YYYYYYYYY.", "YYYYYYYYYYY",
        "YYYYYYYYYYY", "YYYYYYYYYYY", "YYYYYYYYYYY", ".YYYYYYYYY.",
        ".YYYYYYYYY.", "...YYYYY..."
    };
    static const char *const moon[] = {
        "...WWWW...", "..WWWW....", ".WWWW.....", "WWWWW.....", "WWWWW.....",
        "WWWWWW...W", ".WWWWWWWWW", ".WWWWWWWW.", "..WWWWWW..", "....WW...."
    };
    static const char *const ridge[] = {
        ".................L............",
        "................LLL...........",
        "......L........LWDDL..........",
        ".....LLL......LWDDDDL.........",
        "....LWDDL....LWDDDDDDL....L...",
        "...LWDDDDL..LWDDDDDDDDL..LDL..",
        "..LWDDDDDDLLWDDDDDXXDDDLLDDDL.",
        ".LWDDDDDDDDDDDDDXXXXXXDDDDDDDL",
        "LWDDDDDXXDDDDDDXXXXBXXXDDDDDDD",
        "DDDDDDXXXXXDDDXXXXBXXXXXDDDXXD",
        "DDXXDXXXXXXXXXXXXBXXXXXXDDXXXX",
        "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXX",
    };
    static const char *const cloud[] = {"..WWW...", ".WWWWW..", "WWWWWWWW"};
    if(ui.artwork_state == 1) {
        sprite(layer, a, moon, 10, 65, 1, 4);
        pixels(layer,a,22,8,2,6,KIT_PAPER); pixels(layer,a,20,10,6,2,KIT_PAPER);
        pixels(layer,a,48,15,3,3,KIT_SKY);
    } else {
        sprite(layer, a, sun, 10, 65, 1, 4);
        sprite(layer, a, cloud, 3, 5, 11, 3);
    }
    sprite(layer, a, ridge, 12, 0, 26, 4);
}

static void timer_art(lv_layer_t *layer, lv_area_t a)
{
    static const char *const hourglass[] = {
        "WWWWWWWWWWWWW", "XXWWWWWWWWWXX", ".XLLLLLLLLLX.", ".X........X..",
        "..X......X...", "...X....X....", "....X..X.....", ".....XX......",
        ".....XX......", "....X..X.....", "...X....X....", "..X......X...",
        ".X........X..", ".XLLLLLLLLLX.", "XXWWWWWWWWWXX", "WWWWWWWWWWWWW"
    };
    sprite(layer, a, hourglass, 16, 11, 6, 4);
    /* The amount of sand below the neck follows the actual countdown. */
    int stages = ui.artwork_state * 4 / 360;
    for(int i = 0; i < 4; ++i) {
        if(i >= stages)
            pixels(layer,a,20+i*4,20+i*4,32-i*8,3,KIT_YELLOW);
        if(i < stages)
            pixels(layer,a,20+i*4,54-i*4,32-i*8,3,KIT_YELLOW);
    }
    pixels(layer,a,34,37,4,4,KIT_YELLOW);
}

static void tape_art(lv_layer_t *layer, lv_area_t a)
{
    static const char *const tape[] = {
        ".WWWWWWWWWWWWWWWWWWWWW.",
        "WWXXXXXXXXXXXXXXXXXXXWW",
        "WXXLLLLLLLLLLLLLLLLLXXW",
        "WXLLXXXXXXXXXXXXXXXXLXW",
        "WXLXXWWWXXXXXXXWWWXXLXW",
        "WXLXWWXWWXXXXXWWXWWXLXW",
        "WXLXXWWWXXXXXXXWWWXXLXW",
        "WXLLXXXXXXXXXXXXXXXXLXW",
        "WXXLLLLLLLLLLLLLLLLLXXW",
        "WXXXXXXXXXXXXXXXXXXXXXW",
        "WXXXXWWWWWWWWWWWWWXXXXW",
        "WXXXWWXXXXXXXXXXXWWXXXW",
        ".WWWWWWWWWWWWWWWWWWWWW."
    };
    sprite(layer, a, tape, 13, 1, 4, 4);
    if(ui.artwork_state == MEMO_RECORDING) pixels(layer,a,65,41,6,3,KIT_YELLOW);
}

static void draw_art(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    switch((art_t)(intptr_t)lv_event_get_user_data(event)) {
        case ART_HORIZON: horizon(layer, a); break;
        case ART_TIMER: timer_art(layer, a); break;
        case ART_WAVE: tape_art(layer, a); break;
        case ART_LOGO: {
            static const char *const mark[] = {
                "...YY...", ".Y....Y.", "........", "..WWWW..", ".WWWWWW.",
                ".WWWWWW.", "........", "WWWWWWWW", "..WWWW.."
            };
            sprite(layer,a,mark,9,0,0,2);
            break;
        }
        case ART_BELL: {
            static const char *const bell[] = {
                "......YY......", "..W..WWWW..W..", ".W..WWWWWW..W.",
                "W..WWXXXXWW..W", "...WXXXXXXW...", "...WXXXXXXW...",
                "...WXXXXXXW...", "..WWXXXXXXWW..", ".WWWWWWWWWWWW.",
                "......YY......", "......YY......"
            };
            sprite(layer,a,bell,11,0,0,4);
            break;
        }
        case ART_CHEVRON: {
            /* Five 2-pixel steps, 6 by 10, in the middle of an even-sized button. */
            int x = (a.x2 - a.x1 + 1 - 6) / 2, y = (a.y2 - a.y1 + 1 - 10) / 2;
            for(int step = 0; step < 5; ++step) pixels(layer, a, x + 2 * (step < 3 ? step : 4 - step), y + 2 * step, 2, 2, KIT_INK);
            break;
        }
        case ART_GLINT: {
            int ink = ui.artwork_state == 1 ? KIT_PAPER : KIT_YELLOW;
            pixels(layer,a,5,5,2,2,ink);
            if(ui.glint_phase == 1 || ui.glint_phase == 3) {
                pixels(layer,a,3,5,6,2,ink);
                pixels(layer,a,5,3,2,6,ink);
            } else if(ui.glint_phase == 2) {
                pixels(layer,a,1,5,10,2,ink);
                pixels(layer,a,5,1,2,10,ink);
            }
            break;
        }
    }
}

static lv_obj_t *art(lv_obj_t *parent, int x, int y, int w, int h, art_t kind)
{
    lv_obj_t *obj = box(parent, x, y, w, h, KIT_PANEL, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(obj, draw_art, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)kind);
    return obj;
}

static void update_art(int state)
{
    if(ui.artwork_state == state) return;
    ui.artwork_state = state;
    lv_obj_invalidate(ui.art);
}

static void close_drawer(void)
{
    if(ui.drawer) lv_obj_delete(ui.drawer);
    ui.drawer = NULL;
    ui.show_recent = false;
    ui.drawer_beneath_controls = false;
}

static void close_controls(void)
{
    if(ui.controls) lv_obj_delete(ui.controls);
    ui.controls = NULL;
    ui.drawer_beneath_controls = false;
}

/* Every page below Home starts with the same header (header.h): Back, the
   title, up to two actions and the Wi-Fi, Bluetooth and battery icons. */
#define ACTION(text, fill, ink, id) {text, fill, ink, button_event, (void *)(intptr_t)(id)}
static header_parts_t page_header(lv_obj_t *parent, header_t header)
{
    header.back = button_event;
    header.back_user = (void *)(intptr_t)NAV_BACK;
    header_parts_t parts = header_create(parent, &header);
    lv_obj_add_event_cb(parts.back, hold_back, LV_EVENT_LONG_PRESSED, NULL);
    if(parent == ui.screen) ui.clock = parts.clock;
    return parts;
}

static void home_header(void)
{
    lv_obj_t *wordmark = box(ui.screen, 0, 0, 124, 41, KIT_INK, 0);
    clickable(wordmark, NAV_SWITCHER);
    art(wordmark, 15, 10, 16, 18, ART_LOGO);
    label(wordmark, 41, 8, "Daylight", title_font, KIT_PAPER);
    /* A five-pixel disclosure mark keeps the wordmark recognisable as the drawer. */
    box(wordmark, 112, 18, 7, 2, KIT_SKY, 0);
    box(wordmark, 114, 20, 3, 2, KIT_SKY, 0);
    lv_obj_t *power = box(ui.screen, HOME_STATUS_X, 0, 139, 41, KIT_INK, 0);
    clickable(power, NAV_SYSTEM);
    /* One block ending at the right margin: Wi-Fi, Bluetooth, the battery
       and its reading on one line, the power source beneath. Every icon has
       the two-pixel strokes of the reading and shares its centre line. */
    ui.status = status_icons_create(power, 0, 5, true);
    ui.power_readout = label(power, 0, 0, "", body_font, KIT_PAPER);
    lv_obj_align(ui.power_readout, LV_ALIGN_TOP_RIGHT, -4, 4);
    ui.power_detail = label(power, 0, 0, "", small_font, KIT_MUTED);
    lv_obj_align(ui.power_detail, LV_ALIGN_TOP_RIGHT, -5, 25);
    ui.power_wide = false;
    ui.status_x = -1;
    ui.radio_zone = NULL;
#if DAYLIGHT_STAGE >= 4
    /* Touching the radio icons opens the app for the radio in use. */
    ui.radio_zone = box(ui.screen, HOME_STATUS_X + STATUS_RADIOS_LEFT, 0, STATUS_RADIOS_WIDE + 12, 41, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.radio_zone, LV_OPA_TRANSP, 0);
    clickable(ui.radio_zone, NAV_RADIO);
#endif
}

static void home_values(void);

/* The clock-and-focus page is drawn into a Home page container that starts
   below the status line, so it can slide with the other pages. A NULL page
   reports that the container is about to be deleted. */
static void classic_home(lv_obj_t *page)
{
    if(!page) {
        ui.tag = ui.value = ui.art = ui.glint = ui.caption = ui.secondary = NULL;
        cat_attach(NULL);
        return;
    }
    lv_obj_t *hero = box(page, 12, 2, 296, 84, KIT_ROYAL, 1);
    clickable(hero, NAV_CLOCK);
    ui.tag = label(hero, 13, 13, tr("LOCAL TIME"), small_font, KIT_PAPER);
    lv_obj_set_style_text_letter_space(ui.tag, 2, 0);
    ui.value = label(hero, 11, 32, "", value_font, KIT_PAPER);
    ui.art = art(hero, 172, 8, 120, 74, ART_HORIZON);
    ui.glint = art(ui.art, 106, 0, 12, 12, ART_GLINT);
    lv_obj_set_style_bg_color(ui.glint, colour(KIT_ROYAL), 0);
    lv_obj_set_style_bg_opa(ui.glint, LV_OPA_COVER, 0);
    ui.glint_phase = 0;
    ui.glint_tick = lv_tick_get();

    lv_obj_t *suggestion = box(page, 12, 90, 296, 40, KIT_PANEL, 10);
    clickable(suggestion, NAV_SUGGESTION);
    ui.caption = label(suggestion, 12, 8, "", small_font, KIT_MUTED);
    ui.secondary = label(suggestion, 12, 21, "", body_font, KIT_PAPER);
    /* Six pixels from the top, the right and the card's lower edge, with the
       arrow drawn in its middle: a letter sits off-centre in its own box. */
    lv_obj_t *arrow = box(suggestion, 262, 6, 28, 26, KIT_YELLOW, 0);
    lv_obj_add_event_cb(arrow, draw_art, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)ART_CHEVRON);
    button(page, 12, 134, 144, 36, KIT_DEEP, KIT_PAPER, tr("Focus timer"), NAV_FOCUS, NULL);
    button(page, 164, 134, 144, 36, KIT_DEEP, KIT_PAPER, tr("Voice notes"), NAV_NOTES, NULL);
    ui.artwork_state = -1;
    if(ui.loaded) home_values();
    /* The cat lives on this page, in front of everything on it (cat.h). */
    cat_attach(page);
}

#if DAYLIGHT_STAGE >= 4
/* ---- The scenic Home's first page: the whole screen is a landscape whose
   sun and moon keep the hour, with the time, the date and what comes next
   written on the sky, five shortcuts along the foot, and the cat on the ground
   between. The radios and the battery stay at the top right of every page;
   a touch there opens the system controls. ---- */
/* The five apps along the foot of the page, by Library number. */
static const uint8_t dock_apps[] = {13, 51, 31, 12, 21};
static const cat_place_t on_the_ground = {.floor = HOME_SCENE_TALL - 3, .ground = HOME_SCENE_TALL - 3, .left = 14, .right = 306, .home_x = 262, .rub_x = 70,
                                          .pile_x = 301, .bowl_x = 190, .tall = HOME_SCENE_TALL, .around = 16};
static void horizon_values(void);
static void duration(char *out, size_t size, int seconds);
static lv_obj_t *touch_zone(lv_obj_t *parent, int x, int y, int w, int h, int id)
{
    lv_obj_t *zone = box(parent, x, y, w, h, KIT_CLEAR, 0);
    clickable(zone, id);
    lv_obj_set_style_bg_opa(zone, LV_OPA_TRANSP, LV_STATE_PRESSED);
    return zone;
}
static void horizon_home(lv_obj_t *page)
{
    if(!page) {
        ui.tag = ui.value = ui.caption = ui.scene = NULL;
        ui.horizon = false;
        cat_sky(0, 0, 0, NULL);
        cat_attach(NULL);
        return;
    }
    ui.horizon = true;
    ui.scene = lv_image_create(page);
    lv_obj_set_pos(ui.scene, 0, 0);
    touch_zone(page, 6, 8, 200, 76, NAV_CLOCK);
    touch_zone(page, 6, 84, 300, 24, NAV_SUGGESTION);
    /* The picture writes these three lines itself (home_scene.h). The labels
       hold what they say, and show only when there is no picture. */
    ui.value = label(page, 14, 16, "", value_font, KIT_PAPER);
    ui.tag = label(page, 16, 66, "", body_font, KIT_PAPER);
    ui.caption = label(page, 16, 90, "", small_font, KIT_PAPER);
    static const char *const dock_names[] = {N_("Focus"), N_("Notes"), N_("Tasks"), N_("Alarm"), N_("Files")};
    const char *const care[] = {tr("Feed"), tr_at("cat", "Play"), tr("Pet"), tr("Brush"), tr("Nap")};
    _Static_assert(sizeof(care)/sizeof(*care) == CAT_ACTIONS, "One label per cat action");
    bool pet_dock = cat_enabled();
    ui.invite_visible=false;
    ui.care_tile[5]=NULL;
    int count = pet_dock ? 6 : 5;
    int pitch = 60;
    for(int n = 0; n < count; ++n) {
        lv_obj_t *tile = box(page, 12 + n * pitch, HOME_SCENE_TALL, pitch-4, 44, KIT_PANEL, 0);
        const char *caption;
        int nav=NAV_DOCK_FIRST+n;
        if (pet_dock) {
            ui.care_tile[n]=tile;
            ui.care_icon[n]=cat_dock_icon(tile, n, pitch-4);
            if(n==CAT_ACTIONS)lv_obj_add_flag(tile,LV_OBJ_FLAG_HIDDEN);
            if(n==CAT_ACTIONS) {
                caption=V("Invite","Позвать");
                nav=NAV_INVITE;
            } else caption=care[n];
        } else {
            app_icon_create(tile, dock_apps[n], 12, 1, 2);
            caption=tr(dock_names[n]);
        }
        clickable(tile,nav);
        lv_obj_t *name = kit_fitted(tile, 1, 32, count==6?44:54, caption, small_font, KIT_PAPER);
        if(pet_dock) {
            ui.care_label[n]=name;
            lv_obj_set_width(name,54);
        }
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    }
    horizon_values();
    cat_attach_at(page, &on_the_ground);
}
static void horizon_values(void)
{
    const view_t *v = &ui.view;
    char line[64], time[16], date[64], next[160];
    if(v->clock_valid) snprintf(time, sizeof(time), "%02d:%02d", v->hour, v->minute);
    else snprintf(time, sizeof(time), "--:--");
    if(v->clock_valid) home_launcher_date(v, date, sizeof(date));
    else snprintf(date, sizeof(date), "%s", tr("SET THE CLOCK"));
    if(v->focus_state == FOCUS_PAUSED || v->focus_state == FOCUS_RUNNING) {
        char left[80];
        duration(line, sizeof(line), v->focus_seconds);
        snprintf(left, sizeof(left), tr("%s remaining"), line);
        snprintf(next, sizeof(next), "%s: %s", v->focus_state == FOCUS_PAUSED ? tr("SESSION PAUSED") : tr("IN FOCUS"), left);
    } else if(v->focus_state == FOCUS_DONE) snprintf(next, sizeof(next), "%s: %s", tr("SESSION COMPLETE"), tr("Review focus timer"));
    else {
        snprintf(line, sizeof(line), tr("%dm / %s"), v->recommended_minutes, tr(v->recommendation ? v->recommendation : N_("Focus session")));
        snprintf(next, sizeof(next), "%s: %s", tr("NEXT"), line);
    }
    text_if_changed(ui.value, time);
    text_if_changed(ui.tag, date);
    text_if_changed(ui.caption, next);
    /* The sun and the moon move with the minutes, and the colours with them. */
    lv_area_t changed;
    const lv_image_dsc_t *picture = home_scene(v->clock_valid ? v->hour * 60 + v->minute : -1, time, date, next, &changed);
    bool written = picture != NULL;
    if(written != lv_obj_has_flag(ui.value, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_t *lines[] = {ui.value, ui.tag, ui.caption, ui.scene};
        for(int n = 0; n < 4; ++n) lv_obj_set_flag(lines[n], LV_OBJ_FLAG_HIDDEN, n == 3 ? !written : written);
    }
    if(picture && lv_image_get_src(ui.scene) != picture) lv_image_set_src(ui.scene, picture);
    else if(picture && changed.x2 >= changed.x1) {
        lv_area_t at;
        lv_obj_get_coords(ui.scene, &at);
        lv_area_move(&changed, at.x1, at.y1);
        lv_obj_invalidate_area(ui.scene, &changed);
    }
    int x, y, radius;
    if(picture && home_scene_light(&x, &y, &radius)) cat_sky(x, y, radius, home_scene_bright);
    else cat_sky(0, 0, 0, NULL);
}
static void open_docked(int place)
{
    if (cat_enabled()) {
        cat_care((cat_action_t)place);
        return;
    }
    resume_or_open(dock_apps[place]);
}
#ifdef CONFIG_DAYLIGHT_EMODOT
// Both incoming and outgoing Home pages can be visible while dragging.
round_wallpaper_t ui_round_wallpaper(void)
{
    if (ui.page != HOME || !ui.horizon || !ui.scene || ui.controls || ui.drawer ||
        ui.alarm_overlay || lock_locked() || lv_obj_has_flag(ui.scene, LV_OBJ_FLAG_HIDDEN))
        return (round_wallpaper_t){0};
    lv_area_t area;
    lv_obj_get_coords(ui.scene, &area);
    if (area.x2 < 0 || area.x1 >= PAGE_W) return (round_wallpaper_t){0};
    round_wallpaper_t out = {.shift = area.x1 * VIEW_W / PAGE_W};
    out.cells = home_scene_rim(&out.palette);
    return out;
}
#endif
/* A finger held on the cat is a hand on the cat, in either Home. Held on the
   sun or the moon it sends the cat up there. */
static bool held_on_home(lv_point_t at)
{
    enum { AROUND = 26 }; /* a fingertip is some 60 pixels across, three times the disc's radius */
    int x, y, radius;
    if(cat_held(at.x, at.y)) return true;
    if(!ui.horizon || !ui.scene || lv_obj_has_flag(ui.scene, LV_OBJ_FLAG_HIDDEN) || !home_scene_light(&x, &y, &radius)) return false;
    int dx = at.x - x, dy = at.y - y;
    return dx * dx + dy * dy <= (radius + AROUND) * (radius + AROUND) && cat_to_the_sky();
}
/* The radios, the battery and its reading, where the cards have them, without
   the line beneath that names the source. */
static void scenic_status(void)
{
    ui.status_zone = box(ui.screen, HOME_STATUS_X, 0, 139, 26, KIT_CLEAR, 0);
    clickable(ui.status_zone, NAV_SYSTEM);
    lv_obj_set_style_bg_opa(ui.status_zone, LV_OPA_TRANSP, LV_STATE_PRESSED);
    ui.status = status_icons_create(ui.status_zone, 0, 5, true);
    ui.power_readout = label(ui.status_zone, 0, 0, "", body_font, KIT_PAPER);
    lv_obj_align(ui.power_readout, LV_ALIGN_TOP_RIGHT, -4, 4);
    ui.power_detail = ui.radio_zone = NULL;
    ui.power_wide = false;
    ui.status_x = -1;
}
void ui_pin_sd_app(const char *id, const char *title, const char *hash)
{
    if (!id || !title || !hash || ui.view.alarm_ringing) return;
    char package[64], name[49], digest[65];
    if (strnlen(id, sizeof(package)) >= sizeof(package) ||
        strnlen(title, sizeof(name)) >= sizeof(name) || strlen(hash) != 64) return;
    snprintf(package, sizeof(package), "%s", id);
    snprintf(name, sizeof(name), "%s", title);
    memcpy(digest, hash, sizeof(digest));
    activate(NAV_HOME);
    home_launcher_pin_guest(package, name, digest);
}

static void open_home_tile(uint8_t id)
{
    if (id>=ARCADE_FIRST && id<FIDGET_END) {
        ui.game=id-ARCADE_FIRST;
        ui.from_finder=false;
        ui.page=ARCADE;
        ui.app_origin=HOME;
        paint_page();
        return;
    }
    if (id==0) ui_system_controls();
    else if (id==1) activate(NAV_HOME);
    else resume_or_open(id);
}
#endif
static void home_page(void)
{
#if DAYLIGHT_STAGE >= 4
    bool scenic = home_launcher_scenic();
    if(scenic) scenic_status();
    else home_header();
    home_launcher_on_hold(held_on_home);
    home_launcher_open(ui.screen, open_home_tile, paint_page, &ui.view, scenic ? horizon_home : classic_home);
    /* The icons lie over the pages that slide beneath them. */
    if(scenic) lv_obj_move_foreground(ui.status_zone);
#else
    home_header();
    classic_home(box(ui.screen, 0, 42, 320, 198, KIT_INK, 0));
#endif
}

static void focus_page(void)
{
    page_header(ui.screen, (header_t){.title = tr("Focus timer"), .clock = true});
    lv_obj_t *hero = box(ui.screen, 12, 44, 296, 89, KIT_ROYAL, 1);
    ui.tag = label(hero, 13, 7, "", small_font, KIT_MUTED);
    ui.extra = label(hero, 13, 22, "", small_font, KIT_YELLOW);
    lv_obj_set_style_text_letter_space(ui.tag, 1, 0);
    ui.value = label(hero, 10, 33, "", value_font, KIT_PAPER);
    ui.art = art(hero, 208, 5, 78, 78, ART_TIMER);
    const int ids[] = {ACT_PRESET_5, ACT_PRESET_25, ACT_PRESET_50};
    const char *const names[] = {tr("5 min"), tr("25 min"), tr("50 min")};
    for(int i = 0; i < 3; ++i) {
        ui.presets[i] = button(ui.screen, 12 + 101*i, 140, 94, 37, KIT_PANEL, KIT_PAPER, names[i], ids[i], NULL);
        lv_obj_set_style_bg_color(ui.presets[i], colour(KIT_DEEP), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(ui.presets[i], colour(KIT_SKY), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(ui.presets[i], 1, LV_STATE_CHECKED);
    }
    ui.focus_progress = box(ui.screen, 12, 140, 296, 37, KIT_PANEL, 0);
    ui.focus_progress_text = label(ui.focus_progress, 9, 2, "", body_font, KIT_PAPER);
    lv_obj_t *track = box(ui.focus_progress, 9, 27, 278, 5, KIT_LINE, 0);
    ui.focus_progress_fill = box(track, 0, 0, 0, 5, KIT_YELLOW, 0);
    ui.primary = button(ui.screen, 12, 187, 195, 44, KIT_PAPER, KIT_INK, "", ACT_FOCUS_TOGGLE, &ui.primary_text);
    ui.alternate = button(ui.screen, 215, 187, 93, 44, KIT_RAISED, KIT_PAPER, tr("Reset"), ACT_FOCUS_RESET, &ui.alternate_text);
}

static void notes_page(void)
{
    header_parts_t top = page_header(ui.screen, (header_t){.title = tr("Notes"), .action = {
        ACTION(tr("Latest"), KIT_PANEL, KIT_PAPER, ACT_MEMO_LATEST),
        ACTION(tr("Delete"), KIT_PANEL, KIT_MUTED, NAV_CONFIRM_DELETE)}});
    ui.latest = top.action[0];
    ui.delete_button = top.action[1];
    lv_obj_t *hero = box(ui.screen, 12, 45, 296, 91, KIT_ROYAL, 1);
    ui.tag = label(hero, 13, 13, tr("MICROPHONE"), small_font, KIT_MUTED);
    lv_obj_set_style_text_letter_space(ui.tag, 1, 0);
    ui.memo_storage = button(hero, 12, 6, 171, 30, KIT_PANEL, KIT_PAPER, "", ACT_MEMO_STORAGE, &ui.memo_storage_text);
    ui.value = label(hero, 12, 40, "", title_font, KIT_PAPER);
    ui.art = art(hero, 197, 17, 92, 60, ART_WAVE);
    ui.memo_track = box(hero, 13, 75, 165, 5, KIT_DEEP, 0);
    ui.memo_meter = box(ui.memo_track, 0, 0, 0, 5, KIT_SKY, 0);
    ui.memo_meter_width = 0;
    ui.memo_meter_clipping = false;
    ui.previous = button(ui.screen, 12, 140, 39, 41, KIT_PANEL, KIT_PAPER,
                         "<", ACT_MEMO_PREV, NULL);
    ui.next = button(ui.screen, 269, 140, 39, 41, KIT_PANEL, KIT_PAPER,
                     ">", ACT_MEMO_NEXT, NULL);
    ui.caption = label(ui.screen, 0, 0, "", body_font, KIT_MUTED);
    lv_obj_set_width(ui.caption, 211);
    lv_label_set_long_mode(ui.caption, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(ui.caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ui.caption, LV_ALIGN_CENTER, 0, 40);
    ui.primary = button(ui.screen, 12, 187, 144, 44, KIT_PAPER, KIT_INK, "", ACT_MEMO_RECORD, &ui.primary_text);
    ui.alternate = button(ui.screen, 164, 187, 144, 44, KIT_RAISED, KIT_PAPER, tr("Play"), ACT_MEMO_PLAY, &ui.alternate_text);
}

static void note_capture_values(const view_t *v)
{
    bool recording = v->memo_state == MEMO_RECORDING;
    bool playing = v->memo_state == MEMO_PLAYING;
    bool idle = v->memo_state == MEMO_IDLE;
    lv_obj_set_flag(ui.primary, LV_OBJ_FLAG_HIDDEN, playing);
    bool empty = idle && !v->has_memo;
    lv_obj_set_flag(ui.alternate, LV_OBJ_FLAG_HIDDEN, recording || empty);
    lv_obj_set_flag(ui.previous, LV_OBJ_FLAG_HIDDEN, v->memo_count < 2 || !idle);
    lv_obj_set_flag(ui.next, LV_OBJ_FLAG_HIDDEN, v->memo_count < 2 || !idle);
    lv_obj_set_flag(ui.latest, LV_OBJ_FLAG_HIDDEN, empty || !idle);
    lv_obj_set_flag(ui.delete_button, LV_OBJ_FLAG_HIDDEN, empty || !idle);
    lv_obj_set_width(ui.primary, recording || empty ? 296 : 144);
    lv_obj_set_x(ui.alternate, playing ? 12 : 164);
    lv_obj_set_width(ui.alternate, playing ? 296 : 144);
    lv_obj_set_flag(ui.tag, LV_OBJ_FLAG_HIDDEN, idle);
    lv_obj_set_flag(ui.memo_storage, LV_OBJ_FLAG_HIDDEN, !idle);
    lv_obj_set_flag(ui.memo_track, LV_OBJ_FLAG_HIDDEN, !recording);
    if (idle) text_if_changed(ui.memo_storage_text, v->memo_on_sd ? tr("SD card / 30 min >") : tr("Internal / 1 min >"));
    else text_if_changed(ui.tag, recording ? (v->memo_clipping ? tr("MICROPHONE CLIPPING") : tr("MICROPHONE ON")) : tr("SPEAKER ON"));
    if (!recording) return;
    unsigned width = (unsigned)v->memo_level * 165 / 100;
    if (ui.memo_meter_width != width) {
        lv_obj_set_width(ui.memo_meter, width);
        ui.memo_meter_width = width;
    }
    if (ui.memo_meter_clipping != v->memo_clipping) {
        lv_obj_set_style_bg_color(ui.memo_meter, colour(v->memo_clipping ? KIT_YELLOW : KIT_SKY), 0);
        ui.memo_meter_clipping = v->memo_clipping;
    }
}

static bool valid_digit(unsigned digit)
{
    if(ui.digit_count >= 4) return false;
    if(ui.digit_count == 0) return digit <= 2;
    if(ui.digit_count == 1 && ui.input_digits[0] == '2') return digit <= 3;
    if(ui.digit_count == 2) return digit <= 5;
    return true;
}

static void time_pad_values(void)
{
    char text[] = "--:--";
    for(unsigned i = 0; i < ui.digit_count; i++) text[i < 2 ? i : i + 1] = ui.input_digits[i];
    text_if_changed(ui.typed, text);
    for(unsigned i = 0; i < 10; i++) disabled(ui.digits[i], !valid_digit(i));
    disabled(ui.erase_time, ui.digit_count == 0);
    disabled(ui.apply_time, ui.digit_count != 4);
}

static void open_time_pad(void)
{
    ui_cancel_touch();
    lv_obj_t *panel = ui.time_pad = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    ui.digit_count = 0;
    button(panel, 7, 2, 42, 40, KIT_PANEL, KIT_PAPER, "<", NAV_TIME_CANCEL, NULL);
    label(panel, 59, 6, ui.page == ALARM ? tr("Alarm time") : tr("Local time"), body_font, KIT_PAPER);
    label(panel, 59, 28, tr("24 HOUR"), small_font, KIT_SKY);
    ui.typed = label(panel, 198, 10, "", title_font, KIT_YELLOW);
    for(unsigned i = 1; i <= 9; i++) {
        char digit[] = {(char)('0' + i), 0};
        ui.digits[i] = button(panel, 8 + (i - 1) % 3 * 103, 48 + (i - 1) / 3 * 47,
                              98, 43, KIT_PANEL, KIT_PAPER, digit, NAV_DIGIT_0 + i, NULL);
    }
    ui.erase_time = button(panel, 8, 189, 98, 43, KIT_RAISED, KIT_PAPER, tr("Erase"), NAV_TIME_DELETE, NULL);
    ui.digits[0] = button(panel, 111, 189, 98, 43, KIT_PANEL, KIT_PAPER, "0", NAV_DIGIT_0, NULL);
    ui.apply_time = button(panel, 214, 189, 98, 43, KIT_ROYAL, KIT_PAPER, tr("Done"), NAV_TIME_APPLY, NULL);
    time_pad_values();
}

static void repeat_step(lv_event_t *event)
{
    if(ui_touch_is_stationary(lv_event_get_current_target(event))) button_event(event);
}

static void clock_step(int x, const char *name, action_t action)
{
    bool alarm = ui.page == ALARM;
    lv_obj_t *step = button(ui.screen, x, alarm ? 124 : 138, 68, alarm ? 35 : 42,
                            KIT_PANEL, KIT_PAPER, name, action, NULL);
    lv_obj_add_event_cb(step, repeat_step, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)action);
    lv_obj_add_event_cb(step, repeat_step, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)action);
}

static void clock_page(void)
{
    bool alarm = ui.page == ALARM;
    header_t top = {.title = alarm ? tr("Daily alarm") : tr("Set time"), .action = {
        {0}, ACTION(alarm ? tr("Clock") : tr("Alarm"), KIT_PANEL, KIT_SKY, alarm ? NAV_CLOCK : NAV_ALARM)}};
#if DAYLIGHT_STAGE >= 4
    if (!alarm) top.action[0] = (header_action_t)ACTION(tr("Sync"), KIT_DEEP, KIT_PAPER, NAV_CLOCK_SYNC);
#endif
    page_header(ui.screen, top);
    lv_obj_t *fields = box(ui.screen, 12, 45, 296, alarm ? 75 : 89, KIT_ROYAL, 1);
    clickable(fields, NAV_TYPE_TIME);
    lv_obj_t *edit = label(fields, 0, 0, tr("Edit time"), small_font, KIT_YELLOW);
    lv_obj_align(edit, LV_ALIGN_TOP_RIGHT, -9, alarm ? 6 : 14);
    if (alarm) ui.extra = label(fields, 16, 6, "", small_font, KIT_YELLOW);
    else {
        label(fields, 19, 14, tr("HOURS"), small_font, KIT_MUTED);
        label(fields, 165, 14, tr("MINUTES"), small_font, KIT_MUTED);
    }
    int digits_y = alarm ? 22 : 32;
    ui.value = label(fields, 16, digits_y, "", value_font, KIT_PAPER);
    label(fields, 132, digits_y - 2, ":", value_font, KIT_YELLOW);
    ui.secondary = label(fields, 162, digits_y, "", value_font, KIT_PAPER);
    clock_step(12, tr("-1 h"), ACT_HOUR_DOWN);
    clock_step(87, tr("+1 h"), ACT_HOUR_UP);
    clock_step(165, tr("-1 min"), ACT_MIN_DOWN);
    clock_step(240, tr("+1 min"), ACT_MIN_UP);
    if(alarm) {
        button(ui.screen, 12, 163, 144, 32, KIT_PANEL, KIT_SKY,
               tr("Every day"), NAV_REPEAT_MENU, &ui.alarm_repeat_text);
        button(ui.screen, 164, 163, 144, 32, KIT_PANEL, KIT_PAPER,
               "", NAV_ALARM_SOUND, &ui.alarm_sound_text);
        ui.primary = button(ui.screen, 12, 199, 165, 35, KIT_PAPER, KIT_INK,
                            tr("Save alarm"), ACT_ALARM_SAVE, &ui.primary_text);
        ui.alternate = button(ui.screen, 185, 199, 123, 35, KIT_RAISED, KIT_PAPER,
                              "", NAV_ALARM_ALTERNATE, &ui.alternate_text);
    } else {
        ui.primary = button(ui.screen, 12, 187, 296, 44, KIT_PAPER, KIT_INK,
                            tr("Save time"), ACT_CLOCK_SAVE, &ui.primary_text);
    }
}

static void open_choice(bool language)
{
    if (ui.choice_panel) return;
    ui_cancel_touch();
    lv_obj_t *panel = ui.choice_panel = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    button(panel, 8, 3, 66, 40, KIT_PANEL, KIT_PAPER, tr("Back"), NAV_CHOICE_BACK, NULL);
    label(panel, 86, 9, language ? tr("Language") : tr("Repeat alarm"), title_font, KIT_PAPER);
    static const char *const languages[] = {"English", "Русский"};
    int current = language ? (int)lang() : ui.view.edit_repeat;
    for (int i = 0; i < (language ? LANGS : ALARM_REPEATS); ++i) {
        const char *name = language ? languages[i] : tr(repeat_names[i]);
        int action = (language ? NAV_PICK_ENGLISH : NAV_PICK_DAILY) + i;
        lv_obj_t *row = button(panel, 12, 51 + 60*i, 296, 52, i == current ? KIT_DEEP : KIT_PANEL,
                               KIT_PAPER, name, action, NULL);
        if (i == current) {
            lv_obj_add_state(row, LV_STATE_CHECKED);
            box(row, 16, 25, 4, 4, KIT_YELLOW, 0);
            box(row, 20, 29, 4, 4, KIT_YELLOW, 0);
            box(row, 24, 25, 4, 4, KIT_YELLOW, 0);
            box(row, 28, 21, 4, 4, KIT_YELLOW, 0);
        }
    }
}

static void select_alarm_sound(void)
{
    if (!ui.alarm_sound_panel) return;
    for (int i = 0; i < ALARM_VOLUME_LEVELS; ++i) {
        if (model_alarm_volumes[i] == ui.view.alarm_volume)
            lv_obj_add_state(ui.alarm_sound_choices[i], LV_STATE_CHECKED);
        else
            lv_obj_remove_state(ui.alarm_sound_choices[i], LV_STATE_CHECKED);
    }
}

static void alarm_sound_levels(void)
{
    if (ui.alarm_sound_panel) return;
    ui_cancel_touch();
    lv_obj_t *panel = ui.alarm_sound_panel = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    button(panel, 8, 3, 66, 40, KIT_PANEL, KIT_PAPER, tr("Back"), NAV_ALARM_SOUND_BACK, NULL);
    label(panel, 86, 9, tr("Alarm sound"), title_font, KIT_PAPER);
    for (int i = 0; i < ALARM_VOLUME_LEVELS; ++i) {
        char level[8];
        unsigned percent = model_alarm_volumes[i];
        snprintf(level, sizeof(level), "%u%%", percent);
        int x = i ? 12 + ((i - 1) % 2) * 152 : 12;
        int y = i ? 111 + ((i - 1) / 2) * 58 : 53;
        lv_obj_t *item = button(panel, x, y, i ? 144 : 296, 50, KIT_PANEL, KIT_PAPER,
                                percent ? level : tr_at("alarm sound", "Silent"), ACT_ALARM_VOLUME_SILENT + i, NULL);
        lv_obj_set_style_bg_color(item, colour(KIT_ROYAL), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(item, colour(KIT_YELLOW), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(item, 2, LV_STATE_CHECKED);
        ui.alarm_sound_choices[i] = item;
    }
    select_alarm_sound();
}

static void brightness_levels(void)
{
    if (ui.brightness_panel) return;
    lv_obj_t *panel = ui.brightness_panel = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    button(panel, 7, 1, 42, 40, KIT_PANEL, KIT_PAPER, "<", NAV_BRIGHT_CANCEL, NULL);
    label(panel, 58, 9, tr("Brightness"), title_font, KIT_PAPER);
    const char *levels[] = {"20%","40%","60%","80%","100%"};
    for (int i=0; i<5; ++i) {
        int level=20*(i+1);
        button(panel, 12+(i%2)*151, 52+(i/2)*58, 143, 48,
               level==ui.view.brightness ? KIT_ROYAL : KIT_PANEL, KIT_PAPER, levels[i], NAV_BRIGHT_20+i, NULL);
    }
}
/* Settings > PIN lock. Off: a new PIN is typed twice. On: the PIN turns it off. */
static char new_pin[LOCK_PIN_MOST + 1];
static void pin_typed(const char *text, void *context)
{
    const int step = (int)(intptr_t)context;
    if(!text) {
        memset(new_pin, 0, sizeof(new_pin));
        paint_page();
        return;
    }
    if(step == 0) { /* the PIN that is set, to turn the lock off */
        lock_answer_t answer = lock_try(text);
        if(answer == LOCK_RIGHT) {
            lock_clear();
            paint_page();
            toast_show(TOAST_NOTE, tr("PIN lock is off"));
        } else if(answer == LOCK_WRONG && !lock_wait_s()) keyboard_message(tr("Wrong PIN"));
        else {
            char wait[96];
            snprintf(wait, sizeof(wait), tr("Too many wrong tries: wait %u s"), lock_wait_s());
            keyboard_message(wait);
        }
    } else if(step == 1) { /* a new PIN */
        if(!lock_pin_ok(text)) {
            keyboard_message(tr("Use 4 to 8 digits"));
            return;
        }
        snprintf(new_pin, sizeof(new_pin), "%s", text);
        keyboard_open(ui.screen, &(keyboard_t){.title = tr("Repeat the PIN"), .accept = tr("Turn on"), .limit = LOCK_PIN_MOST,
                      .kind = KEYS_DIGITS, .secret = true, .done = pin_typed, .context = (void *)(intptr_t)2});
    } else { /* the same again */
        if(strcmp(text, new_pin)) {
            keyboard_message(tr("Not the same PIN: type it again, or Cancel"));
            return;
        }
        bool set = lock_set(new_pin);
        memset(new_pin, 0, sizeof(new_pin));
        paint_page();
        toast_show(set ? TOAST_NOTE : TOAST_WARN, set ? tr("PIN lock is on") : tr("The PIN could not be saved"));
    }
}
static void ask_pin(void)
{
    bool on = lock_enabled();
    keyboard_open(ui.screen, &(keyboard_t){.title = on ? tr("Current PIN") : tr("New PIN"), .hint = on ? NULL : tr("4 to 8 digits"),
                  .accept = on ? tr("Turn off") : tr("Next"), .limit = LOCK_PIN_MOST, .kind = KEYS_DIGITS, .secret = true,
                  .done = pin_typed, .context = (void *)(intptr_t)(on ? 0 : 1)});
}
/* Settings > Cat: five rows, each changed by a tap. */
static void cat_named(const char *text, void *context)
{
    (void)context;
    if(text) cat_set_name(text);
    paint_page();
}
static void ask_cat_name(void)
{
    keyboard_open(ui.screen, &(keyboard_t){.title = tr("The cat's name"), .value = cat_name(),
#if DAYLIGHT_STAGE >= 4
                  .hint = V("Shown in Versus. Blank hides it.","Имя видно в игре. Можно стереть."),
#else
                  .hint = tr("Shown when it asks for you"),
#endif
                  .accept = tr("Save"), .limit = CAT_NAME_MOST, .done = cat_named});
}
static void cat_row(int n, const char *name, const char *value, int nav, bool live)
{
    lv_obj_t *row = box(ui.screen, 12, 45 + n * 39, 296, 35, KIT_PANEL, 10);
    clickable(row, nav);
    lv_obj_align(label(row, 0, 0, name, body_font, live ? KIT_PAPER : KIT_LINE), LV_ALIGN_LEFT_MID, 11, 0);
    int value_width = 296 - 11 - text_wide(name, body_font) - 8 - 12;
    lv_obj_t *shown = kit_fitted(row, 0, 0, value_width, value, body_font, live ? KIT_SKY : KIT_LINE);
    lv_obj_set_style_text_align(shown, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(shown, LV_ALIGN_RIGHT_MID, -12, 0);
}
#if DAYLIGHT_STAGE >= 4
lv_obj_t *ui_classic_care(lv_obj_t *stage)
{
    lv_obj_t *bar=kit_box(stage,0,87,320,85,KIT_INK);
    lv_obj_add_flag(bar,LV_OBJ_FLAG_CLICKABLE);
    const char *care[]={tr("Feed"),tr_at("cat","Play"),tr("Pet"),tr("Brush"),tr("Nap")};
    kit_fitted(bar,12,6,296,V("Tap a cat to choose","Коснись кота, чтобы выбрать"),KIT_BODY,KIT_SKY);
    for(int i=0;i<CAT_ACTIONS;i++) {
        lv_obj_t *tile=kit_box(bar,12+60*i,31,56,52,KIT_PANEL);
        clickable(tile,NAV_DOCK_FIRST+i);
        cat_dock_icon(tile,i,56);
        lv_obj_t *name=kit_fitted(tile,1,34,54,care[i],small_font,KIT_PAPER);
        lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_CENTER,0);
    }
    return bar;
}

void ui_invite_dock(bool visible)
{
    if(!ui.horizon || !ui.scene || ui.invite_visible==visible || !ui.care_tile[5])return;
    // Do not move a target under a finger that is about to lift.
    for(lv_indev_t *p=lv_indev_get_next(NULL);p;p=lv_indev_get_next(p))
        if(lv_indev_get_state(p)==LV_INDEV_STATE_PRESSED)return;
    ui.invite_visible=visible;
    int pitch=visible?50:60;
    for(int n=0;n<(visible?6:5);n++) {
        lv_obj_set_x(ui.care_tile[n],12+n*pitch);
        lv_obj_set_width(ui.care_tile[n],pitch-4);
        lv_obj_set_x(ui.care_icon[n],(pitch-36)/2);
        lv_obj_set_width(ui.care_label[n],pitch-6);
    }
    if(visible)lv_obj_remove_flag(ui.care_tile[5],LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(ui.care_tile[5],LV_OBJ_FLAG_HIDDEN);
}

bool ui_visits_ready(void)
{
    return ui.page==HOME && !home_launcher_page() && !home_launcher_editing() &&
           !ui.drawer && !ui.controls && !ui.offer_overlay && !ui.alarm_overlay &&
           !ui.power_overlay && !ui.view.alarm_ringing && ui.view.memo_state==MEMO_IDLE && !lock_locked();
}

static void visit_settings(void)
{
    bool linked=visits_linked();
    page_header(ui.screen,(header_t){.title=V("Cat visits","В гости")});
    if(ui.unlink) {
        label(ui.screen,12,61,V("Forget this friend?","Забыть друга?"),title_font,KIT_YELLOW);
        kit_fitted(ui.screen,12,103,296,V("Link both cats again to visit.","Для визитов свяжи котов заново."),small_font,KIT_MUTED);
        button(ui.screen,9,166,145,58,KIT_PANEL,KIT_PAPER,tr("Cancel"),NAV_BACK,NULL);
        button(ui.screen,162,166,149,58,KIT_DEEP,KIT_PAPER,V("Forget","Забыть"),NAV_UNLINK_YES,NULL);
        return;
    }
    lv_obj_t *tip=box(ui.screen,9,46,302,linked?62:106,KIT_PANEL,0);
    if(linked) {
        bool enabled=visits_enabled();
        kit_fitted(tip,10,6,282,enabled?V("Keep both awake on Home","Оба на главном экране"):
                   V("Visits paused","Визиты выключены"),body_font,KIT_PAPER);
        kit_fitted(tip,10,35,282,enabled?V("Invite nearby cats on Scenic Home","Позвать друга можно на пейзаже"):
                   V("Turn on to visit or invite","Включи для встреч с другом"),small_font,KIT_SKY);
        if(enabled) {
            button(ui.screen,9,115,302,51,KIT_ROYAL,KIT_PAPER,V("Visit now","В гости сейчас"),NAV_VISIT_NOW,NULL);
        } else {
            kit_fitted(ui.screen,15,130,290,V("Your cats stay linked.","Коты остаются друзьями."),body_font,KIT_MUTED);
        }
        button(ui.screen,9,173,185,57,enabled?KIT_PANEL:KIT_ROYAL,KIT_PAPER,
               enabled?V("Visits: On","Визиты: вкл"):V("Visits: Off","Визиты: выкл"),NAV_VISIT_SWITCH,NULL);
        button(ui.screen,200,173,111,57,KIT_PANEL,KIT_SKY,V("Unlink","Разорвать"),NAV_UNLINK,NULL);
    } else {
        kit_fitted(tip,10,8,282,V("Two cats, one visit","Два кота вместе"),title_font,KIT_YELLOW);
        label(tip,10,40,V("Tap Link on both cats.","Нажми Связать на обоих."),body_font,KIT_PAPER);
        kit_fitted(tip,10,67,282,V("Auto visits while Home is awake.","Автовизиты на главном экране."),small_font,KIT_MUTED);
        kit_fitted(tip,10,83,282,V("Outfits shared. Ring to recall.","Видны наряды. Звонок вернёт кота."),small_font,KIT_SKY);
        button(ui.screen,9,162,302,66,KIT_ROYAL,KIT_PAPER,V("Link cats","Связать котов"),NAV_VISIT_NOW,NULL);
    }
}
#endif

static void cat_settings(void)
{
    static const char *const volumes[] = {N_("Off"), N_("Quiet"), N_("Normal")};
#if DAYLIGHT_STAGE < 4
    static const char *const coats[] = {N_("White"), N_("Ginger"), N_("Blue")};
#endif
    bool on = cat_enabled();
#if DAYLIGHT_STAGE >= 4
    if(ui.visits) { visit_settings(); return; }
    page_header(ui.screen,(header_t){.title=tr("Cat"),.action={
        ACTION(V("Visits","В гости"),KIT_ROYAL,KIT_PAPER,NAV_VISITS)}});
#else
    page_header(ui.screen, (header_t){.title = tr("Cat")});
#endif
    cat_row(0, tr("Cat"), on ? tr("On") : tr("Off"), NAV_CAT_ON, true);
    cat_row(1, tr("Needs attention"), cat_needs_attention() ? tr("On") : tr("Off"), NAV_CAT_NEEDS, on);
    cat_row(2, tr("Sounds"), tr(volumes[cat_volume()]), NAV_CAT_SOUNDS, on);
#if DAYLIGHT_STAGE >= 4
    cat_row(3, lang()==LANG_RUSSIAN ? "Внешность" : "Appearance", cat_look_label(), NAV_CAT_COAT, true);
#else
    cat_row(3, tr("Coat"), tr(coats[cat_coat()]), NAV_CAT_COAT, on);
#endif
    cat_row(4, tr("Name"), cat_name()[0] ? cat_name() : tr("None"), NAV_CAT_NAME, on);
}
/* Settings > Update: what is installed, where updates come from, how it
   stands, and the one thing to do next. */
static int update_bar_width(const nu_view_t *v)
{
    return v->offer.size ? (int)((uint64_t)v->received * 274 / v->offer.size) : 0;
}
static void update_texts(const nu_view_t *v, char *title, size_t title_size, char *detail, size_t detail_size)
{
    switch(v->state) {
        case NU_CHECKING:
            snprintf(title, title_size, "%s", tr("Checking..."));
            snprintf(detail, detail_size, tr("Asking %s"), v->host);
            break;
        case NU_CURRENT:
            snprintf(title, title_size, "%s", tr("Up to date"));
            snprintf(detail, detail_size, "%s", tr("The source holds this same build"));
            break;
        case NU_AVAILABLE:
            if(strcmp(v->offer.version, v->version)) snprintf(title, title_size, tr("%s is available"), v->offer.version);
            else snprintf(title, title_size, "%s", tr("Another build is available"));
            if(v->message[0]) snprintf(detail, detail_size, "%s", tr(v->message));
            else snprintf(detail, detail_size, tr("Build %s / %lu KB"), v->offer.build, (unsigned long)(v->offer.size / 1024));
            break;
        case NU_DOWNLOADING:
            snprintf(title, title_size, tr("Downloading %u%%"),  v->offer.size ? (unsigned)((uint64_t)v->received * 100 / v->offer.size) : 0);
            snprintf(detail, detail_size, tr("%lu of %lu KB"),  (unsigned long)(v->received / 1024), (unsigned long)(v->offer.size / 1024));
            break;
        case NU_READY:
            snprintf(title, title_size, "%s", tr("Ready to try"));
            snprintf(detail, detail_size, tr("Restart to start %s. It goes back by itself if it fails."), v->offer.version);
            break;
        case NU_FAILED:
            snprintf(title, title_size, "%s", tr("Not updated"));
            snprintf(detail, detail_size, "%s", tr(v->message));
            break;
        default:
            snprintf(title, title_size, "%s", v->source_set ? tr("Not checked yet") : tr("No source set"));
            snprintf(detail, detail_size, "%s", v->source_set ? tr("Check asks the source what it holds") :
                     tr("Set one over USB: daylightctl netupdate source"));
    }
}
static void update_settings(void)
{
    nu_view_t v;
    char title[96], detail[192], text[192];
    netupdate_view(&v);
    ui.update_state = v.state;
    update_texts(&v, title, sizeof(title), detail, sizeof(detail));
    page_header(ui.screen, (header_t){.title = tr("Update")});

    lv_obj_t *row = box(ui.screen, 12, 45, 296, 35, KIT_PANEL, 10);
    lv_obj_align(label(row, 0, 0, tr("Installed"), body_font, KIT_PAPER), LV_ALIGN_LEFT_MID, 11, 0);
    snprintf(text, sizeof(text), "%s / %s", v.version, v.build);
    lv_obj_align(label(row, 0, 0, text, body_font, KIT_SKY), LV_ALIGN_RIGHT_MID, -12, 0);

#ifdef CONFIG_DAYLIGHT_EMODOT
    if(!update_slots_ready()) {
        row = box(ui.screen, 12, 86, 296, 124, KIT_PANEL, 10);
        label(row, 11, 12, V("One-time USB setup", "Настройка через USB"), body_font, KIT_YELLOW);
        label(row, 11, 48, V("Connect EMO-Dot to a computer.", "Подключите EMO-Dot к компьютеру."), small_font, KIT_PAPER);
        label(row, 11, 70, V("Install Daylight with two slots", "Установите Daylight с двумя слотами"), small_font, KIT_PAPER);
        label(row, 11, 88, V("to get updates over Wi-Fi.", "для обновлений по Wi-Fi."), small_font, KIT_PAPER);
        return;
    }
    if(v.source_set && (v.state == NU_IDLE || v.state == NU_CURRENT))
        snprintf(detail, sizeof(detail), "%s", V("Checks every 6 hours on Wi-Fi", "Проверка каждые 6 часов по Wi-Fi"));
#endif
    row = box(ui.screen, 12, 84, 296, 35, KIT_PANEL, 10);
    lv_obj_align(label(row, 0, 0, tr("Source"), body_font, KIT_PAPER), LV_ALIGN_LEFT_MID, 11, 0);
    if(v.source_set) snprintf(text, sizeof(text), "%s%s", v.host, v.plain ? tr(" / NOT ENCRYPTED") : v.token_set ? tr(" / TOKEN") : "");
    else snprintf(text, sizeof(text), "%s", tr("NOT SET"));
    int source_width = 296 - 11 - text_wide(tr("Source"), body_font) - 8 - 12;
    lv_obj_t *source = kit_fitted(row, 0, 0, source_width, text, small_font, v.source_set ? KIT_SKY : KIT_LINE);
    lv_obj_set_style_text_align(source, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(source, LV_ALIGN_RIGHT_MID, -12, 0);

    lv_obj_t *status = box(ui.screen, 12, 123, 296, 64, KIT_PANEL, 10);
    ui.update_title = label(status, 11, 6, title, body_font, v.state == NU_AVAILABLE || v.state == NU_READY ? KIT_YELLOW : KIT_PAPER);
    ui.update_detail = label(status, 11, 29, detail, small_font, KIT_MUTED);
    lv_obj_set_width(ui.update_detail, 274);
    lv_label_set_long_mode(ui.update_detail, LV_LABEL_LONG_WRAP);
    ui.update_bar = NULL;
    if(v.state == NU_DOWNLOADING) {
        lv_obj_t *track = box(status, 11, 48, 274, 6, KIT_RAISED, 0);
        ui.update_bar = box(track, 0, 0, update_bar_width(&v), 6, KIT_YELLOW, 0);
    }

    bool busy = v.state == NU_CHECKING || v.state == NU_DOWNLOADING;
    lv_obj_t *check = button(ui.screen, 12, 193, 144, 39, KIT_PANEL, KIT_PAPER, tr("Check"), NAV_UPDATE_CHECK, NULL);
    disabled(check, busy || !v.source_set || v.state == NU_READY);
    if(v.state == NU_AVAILABLE) button(ui.screen, 164, 193, 144, 39, KIT_ROYAL, KIT_PAPER, tr("Install"), NAV_UPDATE_INSTALL, NULL);
    else if(busy) button(ui.screen, 164, 193, 144, 39, KIT_PANEL, KIT_PAPER, tr("Cancel"), NAV_UPDATE_CANCEL, NULL);
    else if(v.state == NU_READY) button(ui.screen, 164, 193, 144, 39, KIT_ROYAL, KIT_PAPER, tr("Restart"), NAV_RESTART, NULL);
}
/* Automatic checks fetch only the signed release description. The user's
   Install / Update now action is the only path to downloading an image. */
#ifdef CONFIG_DAYLIGHT_EMODOT
/* Polling and Later have independent clocks. The former starts when the
   request starts. The latter starts when the person actually taps Later.
   Both use uptime. Wall time serves only to recover Later after a restart. */
static void service_reminder(void)
{
    uint32_t now = ui.view.uptime_seconds;
    if(!checks.reminder_loaded) {
        checks.reminder_loaded = true;
        if(settings_read("dl_update", "later_v1", &checks.later, sizeof(checks.later)))
            checks.remind_at = now + UPDATE_INTERVAL_S; /* cap the wait while the clock is unset */
    }
    if(!ui.view.clock_valid || now >= checks.remind_at) return;
    uint32_t wall = (uint32_t)ui.view.day * 86400 + ui.view.hour * 3600 + ui.view.minute * 60 + ui.view.second;
    if(checks.save_when_set) {
        reminder_t later = {checks.later.build, wall + (checks.remind_at - now)};
        settings_write("dl_update", "later_v1", &later, sizeof(later));
        checks.save_when_set = false;
    } else if(checks.later.until) {
        uint32_t left = checks.later.until - wall;
        checks.remind_at = left <= UPDATE_INTERVAL_S ? now + left : 0;
        checks.later.until = 0;
    }
}
static void postpone_update(void)
{
    checks.later = (reminder_t){.build = checks.offered};
    checks.remind_at = ui.view.uptime_seconds + UPDATE_INTERVAL_S;
    checks.save_when_set = true;
    service_reminder();
}

static bool touching(void)
{
    for(lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
        if(lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) return true;
    return false;
}
static void look_for_update(void)
{
    service_reminder();
    uint32_t now = ui.view.uptime_seconds;
    radio_wifi_t wifi = status_icons_read().wifi;
    checks.online = wifi >= RADIO_WIFI_WEAK && wifi <= RADIO_WIFI_STRONG;
    if(!checks.online) {
        if(checks.retry) checks.next_check = 0;
        return;
    }
    if(now < checks.next_check || ui.offer == OFFER_ASKED || ui.restart_when_ready ||
       !update_slots_ready() || update_on_trial()) return;
    nu_view_t v;
    netupdate_view(&v);
    if(!v.source_set || v.state == NU_READY || v.state == NU_DOWNLOADING || v.state == NU_CHECKING) return;
    /* Retire an unanswered question before refreshing its signed release.
       Never take a button from under a finger or replace a pending install. */
    if((ui.offer_overlay || (ui.page == SETTINGS && ui.update_page)) && touching()) return;
    if(ui.offer_overlay) {
        lv_obj_delete(ui.offer_overlay);
        ui.offer_overlay = NULL;
    }
    checks.next_check = now + UPDATE_INTERVAL_S;
    checks.retry = !netupdate_check();
    ui.offer = checks.retry ? OFFER_OVER : OFFER_ASKED;
}

/* The top layer can hold an active voice shortcut or other modal. Check
   what's interactive at the center rather than counting decorations. */
static bool can_offer_update(void)
{
    if(checks.later.build == checks.offered && ui.view.uptime_seconds < checks.remind_at) return false;
    lv_point_t center = {160, 120};
    if(!checks.online || !ui_visits_ready() || ui.view.focus_state == FOCUS_RUNNING ||
       !update_power_ok() || lv_indev_search_obj(lv_layer_top(), &center) ||
       lv_display_get_inactive_time(NULL) < 800 || touching()) return false;
#ifdef ESP_PLATFORM
    if(standby_screen() != SCREEN_LIT) return false;
#endif
    return true;
}
#else
/* CoreS3 checks once at the first Wi-Fi connection. */
static void look_for_update(void)
{
    if(ui.offer != OFFER_WAITS) return;
    nu_view_t v;
    netupdate_view(&v);
    ui.offer = v.source_set && v.state == NU_IDLE && !netupdate_busy() && netupdate_check() ? OFFER_ASKED : OFFER_OVER;
}
#endif
static void offer_update(void)
{
    if(ui.offer != OFFER_FOUND || ui.offer_overlay || ui.page != HOME || ui.controls || ui.drawer) return;
    if(ui.alarm_overlay || ui.view.alarm_ringing || ui.power_overlay || ui.discard_overlay || ui.delete_overlay) return;
    if(keyboard_is_open() || lock_locked()) return;
#ifdef CONFIG_DAYLIGHT_EMODOT
    if(!can_offer_update()) return;
#endif
#if DAYLIGHT_STAGE >= 4
    if(home_launcher_editing() || visits_active() || visits_finding() || visits_asking() || visits_waiting()) return;
#endif
    nu_view_t v;
    netupdate_view(&v);
    if(v.state != NU_AVAILABLE) { /* someone looked again meanwhile */
        ui.offer = OFFER_OVER;
        return;
    }
    char line[96];
#if DAYLIGHT_STAGE >= 4
    voice_shortcut_bezel_cancel();
#endif
    ui_cancel_touch();
    ui.offer_overlay = box(lv_layer_top(), 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.offer_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(ui.offer_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *panel = box(ui.offer_overlay, 15, 37, 290, 166, KIT_PANEL, 12);
    label(panel, 14, 14, tr("UPDATE OVER WI-FI"), small_font, KIT_SKY);
    if(strcmp(v.offer.version, v.version)) snprintf(line, sizeof(line), tr("Update to %s?"), v.offer.version);
    else snprintf(line, sizeof(line), "%s", tr("Install the new build?"));
#ifdef CONFIG_DAYLIGHT_EMODOT
    const lv_font_t *font = text_wide(line, title_font) <= 264 ? title_font : body_font;
    kit_fitted(panel, 13, 36, 264, line, font, KIT_PAPER);
    lv_obj_align(label(panel, 0, 0, V("Later = 6h", "Позже = 6 ч"), small_font, KIT_MUTED), LV_ALIGN_TOP_RIGHT, -14, 14);
#else
    label(panel, 13, 36, line, title_font, KIT_PAPER);
#endif
    snprintf(line, sizeof(line), tr("%lu KB, then a restart"), (unsigned long)(v.offer.size / 1024));
    label(panel, 14, 74, line, body_font, KIT_MUTED);
    button(panel, 12, 108, 127, 44, KIT_RAISED, KIT_PAPER, tr("Later"), NAV_UPDATE_LATER, NULL);
    button(panel, 147, 108, 131, 44, KIT_ROYAL, KIT_PAPER, tr("Update now"), NAV_UPDATE_NOW, NULL);
}
void ui_update_offer_reset(void)
{
    if(ui.offer_overlay) lv_obj_delete(ui.offer_overlay);
    ui.offer_overlay = NULL;
    ui.offer = OFFER_WAITS;
#ifdef CONFIG_DAYLIGHT_EMODOT
    memset(&checks, 0, sizeof(checks));
#endif
    ui.restart_when_ready = false;
}

/* The update moved on: the page follows, without waiting to be asked. */
static void update_changed(unsigned which, void *user)
{
    (void)which;
    (void)user;
    if(ui.offer == OFFER_ASKED || ui.restart_when_ready) {
        nu_view_t now;
        netupdate_view(&now);
        if(ui.offer == OFFER_ASKED && now.state != NU_CHECKING) {
            ui.offer = now.state == NU_AVAILABLE ? OFFER_FOUND : OFFER_OVER;
#ifdef CONFIG_DAYLIGHT_EMODOT
            checks.retry = now.state == NU_FAILED;
            if(now.state == NU_AVAILABLE) checks.offered = (uint32_t)strtoul(now.offer.build, NULL, 16);
#else
            offer_update();
#endif
        }
#ifdef CONFIG_DAYLIGHT_EMODOT
        if(ui.view.alarm_ringing || ui.alarm_overlay || lock_locked() || ui.controls || ui.drawer ||
           ui.power_overlay || ui.view.memo_state != MEMO_IDLE) ui.restart_when_ready = false;
#endif
        if(ui.restart_when_ready && (ui.page != SETTINGS || !ui.update_page)) ui.restart_when_ready = false; /* they went elsewhere */
        else if(ui.restart_when_ready && now.state == NU_READY) {
            ui.restart_when_ready = false;
            ui.dispatch(ACT_REBOOT);
            return;
        } else if(ui.restart_when_ready && now.state != NU_DOWNLOADING) ui.restart_when_ready = false;
    }
    if(ui.page != SETTINGS || !ui.update_page || ui.controls) return;
    nu_view_t v;
    netupdate_view(&v);
    if((int)v.state != ui.update_state || v.state != NU_DOWNLOADING || !ui.update_bar) {
        paint_page();
        return;
    }
    char title[96], detail[192];
    update_texts(&v, title, sizeof(title), detail, sizeof(detail));
    text_if_changed(ui.update_title, title);
    text_if_changed(ui.update_detail, detail);
    lv_obj_set_width(ui.update_bar, update_bar_width(&v));
}
static void standby_settings(void)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    page_header(ui.screen, (header_t){.title = tr("Touch shortcuts")});
    const char *pairs[][2] = {
        {tr("Quick controls"), tr("Tap Daylight at the top")},
        {tr("Back / Home / Switch app"), tr("Tap the three buttons below")},
        {tr("Speaker volume"), tr("Hold the left or right button")},
        {tr("Voice Shortcuts"), tr("Hold Home and speak")}
    };
    for (int i=0; i<4; ++i) {
        lv_obj_t *row = box(ui.screen, 10, 43 + 48*i, 300, 44, KIT_PANEL, 1);
        kit_fitted(row, 9, 3, 282, pairs[i][0], body_font, KIT_PAPER);
        kit_fitted(row, 9, 26, 282, pairs[i][1], small_font, KIT_SKY);
    }
    return;
#endif
    page_header(ui.screen, (header_t){.title = tr("Standby")});
    lv_obj_t *desk = box(ui.screen, 12, 45, 296, 59, KIT_PANEL, 10);
    clickable(desk, ACT_DESK_STANDBY_TOGGLE);
    label(desk, 11, 5, tr("Desk standby"), body_font, KIT_PAPER);
    label(desk, 11, 30, tr("Less power while the screen is off"), small_font, KIT_MUTED);
    ui.desk_value = label(desk, 0, 0, "", body_font, KIT_SKY);
    lv_obj_align(ui.desk_value, LV_ALIGN_TOP_RIGHT, -11, 5);

    button(ui.screen, 12, 112, 296, 43, KIT_ROYAL, KIT_PAPER, tr("Sleep until alarm"),
           NAV_SLEEP_UNTIL_ALARM, NULL);
    ui.standby_message = label(ui.screen, 15, 169, "", small_font, KIT_MUTED);
    lv_obj_set_width(ui.standby_message, 290);
    lv_label_set_long_mode(ui.standby_message, LV_LABEL_LONG_WRAP);
}

static void settings_section(int y, const char *title)
{
    lv_obj_t *heading = label(ui.settings_list, 10, y, title, small_font, KIT_SKY);
    lv_obj_set_style_text_letter_space(heading, 1, 0);
}

static lv_obj_t *settings_row(int y, const char *name, const char *detail, const char *value, int action)
{
    lv_obj_t *row = box(ui.settings_list, 4, y, 298, 44, KIT_PANEL, 1);
    clickable(row, action);
    label(row, 10, 4, name, body_font, KIT_PAPER);
    kit_fitted(row, 10, 26, 277, detail, small_font, KIT_MUTED);
    lv_obj_t *shown = label(row, 0, 0, value, body_font, KIT_SKY);
    lv_obj_align(shown, LV_ALIGN_TOP_RIGHT, -10, 4);
    return shown;
}

static void settings_page(void)
{
    if(ui.cat_page) {
        cat_settings();
        return;
    }
    if(ui.update_page) {
        update_settings();
        return;
    }
    if(ui.standby_page) {
        standby_settings();
        return;
    }
    page_header(ui.screen, (header_t){.title = tr("Settings"), .action = {
        ACTION(tr("System"), KIT_PANEL, KIT_SKY, NAV_SYSTEM)}});
    ui.settings_list = kit_scroll(ui.screen, 6, 41, 308, 199);
    settings_section(3, tr("Display and power"));
    lv_obj_t *light = box(ui.settings_list, 4, 20, 298, 46, KIT_PANEL, 1);
    clickable(light, NAV_BRIGHT_LEVELS);
    label(light, 10, 4, tr("Brightness"), body_font, KIT_PAPER);
    label(light, 10, 26, tr("PICK LEVEL >"), small_font, KIT_SKY);
    ui.previous = button(light, 135, 1, 44, 44, KIT_RAISED, KIT_PAPER, "-", ACT_BRIGHT_DOWN, NULL);
    ui.value = label(light, 0, 0, "", body_font, KIT_PAPER);
    lv_obj_align(ui.value, LV_ALIGN_CENTER, 65, 0);
    ui.next = button(light, 251, 1, 44, 44, KIT_RAISED, KIT_PAPER, "+", ACT_BRIGHT_UP, NULL);

    ui.secondary = settings_row(70, tr("Auto dim"), tr("1 MIN, OFF AFTER 5"),
                                ui.view.auto_dim ? tr("On") : tr("Off"), ACT_DIM_TOGGLE);
    ui.awake_value = settings_row(118, tr("Stay awake"), tr("WHILE USB IS CONNECTED"),
                                  ui.view.plugged_awake ? tr("On") : tr("Off"), ACT_PLUGGED_AWAKE_TOGGLE);
#ifdef CONFIG_DAYLIGHT_EMODOT
    ui.desk_value = settings_row(166, tr("Touch shortcuts"), tr("VOLUME, VOICE AND NAVIGATION"), ">", NAV_STANDBY);
#else
    ui.desk_value = settings_row(166, tr("Standby"), tr("Desk standby / Sleep until alarm"),
                                 ui.view.desk_standby ? tr("On") : tr("Off"), NAV_STANDBY);
#endif

    settings_section(218, tr("Personalization"));
    settings_row(235, tr("Language"), "ENGLISH / РУССКИЙ", lang() == LANG_RUSSIAN ? "RU" : "EN", NAV_LANGUAGE);
    settings_row(283, tr("Cat"), tr("ON THE CLOCK CARD >"), cat_enabled() ? tr("On") : tr("Off"), NAV_CAT);

    settings_section(335, tr("Device"));
    settings_row(352, tr("PIN lock"), tr("START, DISPLAY OFF"), lock_enabled() ? tr("On") : tr("Off"), NAV_PIN);
    nu_view_t update;
    netupdate_view(&update);
    char installed[24];
    snprintf(installed, sizeof(installed), "%s >", update.version);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if(!update_slots_ready()) {
        settings_row(400, tr("Update"), V("ONE-TIME USB SETUP", "НАСТРОЙКА ЧЕРЕЗ USB"), installed, NAV_UPDATE);
        return;
    }
#endif
    settings_row(400, tr("Update"), tr("UPDATE OVER WI-FI"),
                 update.state == NU_AVAILABLE || update.state == NU_READY ? tr("NEW >") : installed, NAV_UPDATE);
}

static void controls_values(void)
{
    if(!ui.controls) return;
    char percent[12];
    snprintf(percent, sizeof(percent), "%d%%", ui.view.volume);
    text_if_changed(ui.volume, percent);
    disabled(ui.volume_down, ui.view.volume <= 0);
    disabled(ui.volume_up, ui.view.volume >= 100);
    text_if_changed(ui.controls_caption, ui.view.system_error[0] ? tr(ui.view.system_error) :
#ifdef CONFIG_DAYLIGHT_EMODOT
                    tr("Use the power switch to turn off"));
#else
                    tr("PRESS PWR AGAIN TO GO BACK"));
#endif
}

static void open_controls(void)
{
#if DAYLIGHT_STAGE >= 4
    arcade_pause();
    voice_shortcut_interrupt();
#endif
    ui_cancel_touch();
    ui.drawer_beneath_controls = ui.drawer != NULL;
    lv_obj_t *panel = ui.controls = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    button(panel, 7, 1, 42, 40, KIT_INK, KIT_PAPER, "<", NAV_BACK, NULL);
    label(panel, 52, 9, tr("Quick controls"), title_font, KIT_PAPER);
    button(panel, 12, 45, 144, 43, KIT_ROYAL, KIT_PAPER, tr("Home"), NAV_HOME, NULL);
    button(panel, 164, 45, 144, 43, KIT_DEEP, KIT_PAPER, tr("Switch app"), NAV_SWITCHER, NULL);
    lv_obj_t *volume = box(panel, 12, 97, 296, 60, KIT_PANEL, 10);
    label(volume, 12, 10, tr("SPEAKER VOLUME"), small_font, KIT_MUTED);
    ui.volume = label(volume, 11, 26, "", title_font, KIT_PAPER);
    ui.volume_down = button(volume, 164, 7, 56, 44, KIT_RAISED, KIT_PAPER, "-", ACT_VOLUME_DOWN, NULL);
    ui.volume_up = button(volume, 229, 7, 56, 44, KIT_RAISED, KIT_PAPER, "+", ACT_VOLUME_UP, NULL);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if(lock_enabled()) button(panel, 12, 166, 144, 43, KIT_DEEP, KIT_PAPER, tr("Lock"), NAV_LOCK, NULL);
    button(panel, lock_enabled() ? 164 : 12, 166, lock_enabled() ? 144 : 296, 43, KIT_PANEL, KIT_PAPER, tr("Restart"), NAV_RESTART, NULL);
#else
    if(lock_enabled()) {
        button(panel, 12, 166, 64, 43, KIT_DEEP, KIT_PAPER, tr("Lock"), NAV_LOCK, NULL);
        button(panel, 84, 166, 100, 43, KIT_PANEL, KIT_PAPER, tr_at("narrow", "Restart"), NAV_RESTART, NULL);
        button(panel, 192, 166, 116, 43, KIT_PANEL, KIT_YELLOW, tr("Power off"), NAV_POWER_OFF, NULL);
    } else {
        button(panel, 12, 166, 144, 43, KIT_PANEL, KIT_PAPER, tr("Restart"), NAV_RESTART, NULL);
        button(panel, 164, 166, 144, 43, KIT_PANEL, KIT_YELLOW, tr("Power off"), NAV_POWER_OFF, NULL);
    }
#endif
    ui.controls_caption = label(panel, 13, 218, "", small_font, KIT_MUTED);
    controls_values();
}

static unsigned current_program(void)
{
    if(ui.page == PROGRAM) return ui.active_id;
    for(int i = 0; i < SHELL_PAGES; ++i)
        if(shell_pages[i].page == ui.page) return shell_pages[i].id;
    return 0;
}

static void remember_program(void)
{
    unsigned id = current_program();
    if(id < 2 || ui.qualifying) return;
    unsigned end = 0;
    while(end < 3 && ui.recent[end] && ui.recent[end] != id) ++end;
    memmove(ui.recent + 1, ui.recent, end);
    ui.recent[0] = (uint8_t)id;
}

static void launch_program(uint8_t id)
{
    ui.from_finder = ui.page == PROGRAM && ui.active_id == APP_FINDER && id != APP_FINDER;
    ui.app_origin = LIBRARY;
    for(int i = 0; i < SHELL_PAGES; ++i)
        if(shell_pages[i].id == id) {
            activate(shell_pages[i].nav);
            return;
        }
    ui.active_id = id;
    ui.page = PROGRAM;
    paint_page();
}

static void resume_or_open(unsigned id)
{
    if(!library_available(id)) return;
    close_drawer();
    close_controls();
    if(current_program() == id) return;
    if(ui.time_pad) {
        lv_obj_delete(ui.time_pad);
        ui.time_pad = NULL;
    }
    launch_program((uint8_t)id);
    ui.from_finder = false;
    ui.app_origin = HOME;
}

static const uint8_t shortcut_ids[] = {1, 13, 51, 11, 12, 2};

static void open_app(uint8_t slot)
{
    if(slot < sizeof(shortcut_ids)) resume_or_open(shortcut_ids[slot]);
}

static void reorder_apps(const uint8_t order[6])
{
    action_t action = model_order_action(ui.view.app_order, order);
    if(action != ACT_NONE) ui.dispatch(action);
}

static void draw_drawer(void)
{
    lv_obj_t *panel = ui.drawer;
    lv_obj_clean(panel);
    header_parts_t top = page_header(panel, (header_t){.title = ui.show_recent ? tr("Recent") : tr("Switch app"), .action = {
        ACTION(ui.show_recent ? tr_at("action", "Pinned") : tr("Recent"), KIT_PANEL, KIT_PAPER, NAV_RECENT),
        ACTION(tr_at("action", "Library"), KIT_DEEP, KIT_PAPER, NAV_LIBRARY)}});
    disabled(top.action[0], !ui.recent[0]);
    unsigned current = current_program();
    if(ui.show_recent) {
        for(unsigned i = 0; i < 4 && ui.recent[i]; ++i) {
            unsigned id = ui.recent[i];
            lv_obj_t *row = box(panel, 12, 46 + 46 * i, 296, 42, id == current ? KIT_DEEP : KIT_PANEL, 1);
            clickable(row, NAV_RECENT_FIRST + i);
            app_icon_create(row, id, 9, 4, 2);
            label(row, 49, 12, library_name(id), body_font, KIT_PAPER);
            if(id == current) label(row, 243, 17, tr("OPEN"), small_font, KIT_YELLOW);
        }
    } else {
        unsigned selected = 0;
        while(selected < sizeof(shortcut_ids) && shortcut_ids[selected] != current) ++selected;
        app_list_create(panel, ui.view.app_order, selected, open_app, reorder_apps);
    }
}

static void open_drawer(void)
{
#if DAYLIGHT_STAGE >= 4
    arcade_pause();
    voice_shortcut_interrupt();
#endif
    ui_cancel_touch();
    if(ui.drawer) {
        lv_obj_move_to_index(ui.drawer, -1);
        return;
    }
    ui.drawer = box(ui.screen, 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_add_flag(ui.drawer, LV_OBJ_FLAG_CLICKABLE);
    draw_drawer();
}

static bool back_in_program(void)
{
    return ui.mounted && ui.mounted->back();
}

/* ---- an app left for Home is kept, and comes back as it was ---- */
static void drop_kept(void)
{
    if(!ui.kept.content) return;
    worker_unseen(NULL);
    ui.kept.host->close();
    lv_obj_delete(ui.kept.content);
    ui.kept.content = NULL;
    ui.kept.host = NULL;
    ui.kept.id = 0;
}
/* Called in place of closing the mounted app. Its page moves to the bottom
   layer, hidden; the app is not told, and goes on as if it were showing. */
static bool keep_mounted(void)
{
    if(!ui.going_home || ui.qualifying || !ui.mounted || !ui.content || !ui.mounted->keep || !ui.mounted->keep()) return false;
    /* The keyboard belongs to the screen, not to the app's page: it would be lost. */
    if(keyboard_is_open()) return false;
    drop_kept();
    ui.kept.content = ui.content;
    ui.kept.host = ui.mounted;
    ui.kept.id = ui.mounted_id;
    lv_obj_add_flag(ui.content, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_parent(ui.content, lv_layer_bottom());
    worker_unseen(ui.mounted->jobs);
    return true;
}
unsigned ui_kept_app(void) { return ui.kept.content ? ui.kept.id : 0; }
unsigned ui_showing_app(void) { return current_program(); }
void ui_release_kept(void) { drop_kept(); }

#if DAYLIGHT_STAGE >= 4
static void leave_game(void) { activate(NAV_BACK); }
#endif
static void paint_page(void)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    if(ui.page != SETTINGS || !ui.update_page) ui.restart_when_ready = false;
#endif
#if DAYLIGHT_STAGE >= 4
    voice_shortcut_bezel_cancel();
#endif
    ui_cancel_touch();
    remember_program();
    if(ui.mounted && !keep_mounted()) ui.mounted->close();
    ui.going_home = false;
    ui.mounted = NULL;
    ui.content = NULL;
#if DAYLIGHT_STAGE >= 4
    home_launcher_close();
    if (ui.page != HOME) home_launcher_leave();
#endif
    if (ui.settings_list) {
        ui.settings_scroll = ui.page == SETTINGS ? lv_obj_get_scroll_y(ui.settings_list) : 0;
        ui.settings_list = NULL;
    }
    ui.extra = ui.glint = ui.latest = ui.brightness_panel = NULL;
    ui.scene = ui.status_zone = NULL;
    ui.horizon = false;
    ui.mounted_id = 0;
    ui.time_pad = ui.alarm_sound_panel = ui.choice_panel = NULL;
    ui.time_edited = false;
    ui.reset_armed = false;
    /* The page is built first and refreshed once (kit_hold). */
    kit_hold();
    lv_obj_clean(ui.screen);
    ui.artwork_state = -1;
    ui.clock = NULL;
    switch(ui.page) {
#if DAYLIGHT_STAGE >= 4
        case ARCADE: arcade_open(ui.screen, ui.game, leave_game); break;
#endif
        case HOME: home_page(); break;
        case FOCUS: focus_page(); break;
        case NOTES: notes_page(); break;
        case CLOCK:
        case ALARM: clock_page(); break;
        case SETTINGS: settings_page(); break;
        case LIBRARY:
        case PROGRAM: {
            bool listing = ui.page == LIBRARY;
            page_header(ui.screen, (header_t){.title = listing ? tr("Library") : library_name(ui.active_id),
                                              .app = listing ? 0 : ui.active_id});
            if(!listing && ui.kept.content && ui.kept.id == ui.active_id && !ui.qualifying) {
                /* The app left for Home: its page returns as it was. */
                ui.content = ui.kept.content;
                ui.mounted = ui.kept.host;
                ui.mounted_id = ui.kept.id;
                ui.kept.content = NULL;
                ui.kept.host = NULL;
                ui.kept.id = 0;
                worker_unseen(NULL);
                lv_obj_set_parent(ui.content, ui.screen);
                lv_obj_remove_flag(ui.content, LV_OBJ_FLAG_HIDDEN);
                if(ui.mounted->resume) ui.mounted->resume();
                break;
            }
            /* One app at a time: another one opening ends the one that was kept. */
            if(!listing) drop_kept();
            lv_obj_t *content = box(ui.screen, 0, 42, 320, 198, KIT_INK, 0);
            if(listing) library_open(content, launch_program);
            else {
                ui.mounted_id = ui.active_id;
                ui.mounted = apps_host(ui.active_id);
                ui.content = content;
                if(ui.mounted) ui.mounted->open(ui.active_id, content, launch_program);
            }
            break;
        }
    }
    kit_release(true);
    if (ui.settings_list && ui.settings_scroll > 0) lv_obj_scroll_to_y(ui.settings_list, ui.settings_scroll, LV_ANIM_OFF);
    if(ui.loaded) render_values();
}

static void duration(char *out, size_t size, int seconds)
{
    if(seconds < 0) seconds = 0;
    snprintf(out, size, "%02d:%02d", seconds / 60, seconds % 60);
}

static const char *source_text(power_source_t source)
{
    switch(source) {
        case POWER_USB: return "USB";
        case POWER_EXTERNAL: return tr("External");
        case POWER_BATTERY: return tr("Battery");
        default: return tr("Source unknown");
    }
}

static const char *charge_text(const power_state_t *power)
{
    switch(power->charge) {
        case CHARGE_CHARGING: return tr("charging");
        case CHARGE_DISCHARGING: return tr("discharging");
        case CHARGE_FULL: return tr("full");
        case CHARGE_IDLE: return tr("idle");
        default: return tr("charge ?");
    }
}

static void show_power(void)
{
    const power_state_t *p = &ui.view.power;
    const char *source = source_text(p->source);
    char reading[28], detail[48];
    bool percent_known = p->present == BATTERY_PRESENT && p->battery_pct >= 0 && p->battery_pct <= 100;
    if(p->present == BATTERY_ABSENT) snprintf(reading, sizeof(reading), tr("No battery"));
    else if(p->present == BATTERY_UNKNOWN) snprintf(reading, sizeof(reading), tr("Batt. ?"));
    else if(percent_known) kit_battery_text(reading, sizeof(reading), p->battery_pct);
    else snprintf(reading, sizeof(reading), "--%%");

    if(ui.page == HOME && ui.power_readout) {
        if(p->present == BATTERY_ABSENT || (p->present == BATTERY_UNKNOWN && p->charge == CHARGE_UNKNOWN))
            snprintf(detail, sizeof(detail), "%s", p->source == POWER_USB ? tr("USB power") : p->source == POWER_EXTERNAL ? tr("External power") :
                     p->source == POWER_BATTERY ? tr("Battery power") : source);
        else
            snprintf(detail, sizeof(detail), "%s / %s", p->source == POWER_UNKNOWN ? tr("Source ?") : source,
                     charge_text(p));
#ifdef CONFIG_DAYLIGHT_EMODOT
        if(percent_known) snprintf(detail, sizeof(detail), "%s", p->usb_host ? tr("USB power") : tr("Battery estimate"));
#endif
        /* A reading in words is set smaller, so the line keeps its length. */
        bool wide = strlen(reading) > 5;
        if(wide != ui.power_wide) {
            ui.power_wide = wide;
            lv_obj_set_style_text_font(ui.power_readout, wide ? small_font : body_font, 0);
            lv_obj_align(ui.power_readout, LV_ALIGN_TOP_RIGHT, -4, wide ? 8 : 4);
        }
        text_if_changed(ui.power_readout, reading);
        if(ui.power_detail) text_if_changed(ui.power_detail, detail);
        /* The icons sit four pixels left of the reading, whatever its width. */
        lv_point_t size;
        lv_text_get_size(&size, reading, wide ? small_font : body_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        int x = 139 - 4 - size.x - 4 - STATUS_ICONS_WIDE;
        if(x != ui.status_x) {
            ui.status_x = x;
            lv_obj_set_x(ui.status, x);
            if(ui.radio_zone) lv_obj_set_x(ui.radio_zone, HOME_STATUS_X + x + STATUS_RADIOS_LEFT - 6);
        }
    }
}

static void home_values(void)
{
    const view_t *v = &ui.view;
    char line[64], clock[24];
    if(v->clock_valid) snprintf(clock, sizeof(clock), "%02d:%02d", v->hour, v->minute);
    else snprintf(clock, sizeof(clock), "--:--");
    text_if_changed(ui.value, clock);
    text_if_changed(ui.tag, v->clock_valid ? tr("LOCAL TIME") : tr("SET THE CLOCK"));
    update_art(v->clock_valid && (v->hour < 6 || v->hour >= 18));
    if(v->focus_state == FOCUS_PAUSED || v->focus_state == FOCUS_RUNNING) {
        duration(line, sizeof(line), v->focus_seconds);
        text_if_changed(ui.caption, v->focus_state == FOCUS_PAUSED ? tr("SESSION PAUSED") : tr("IN FOCUS"));
        char remaining[80];
        snprintf(remaining, sizeof(remaining), tr("%s remaining"), line);
        text_if_changed(ui.secondary, remaining);
    } else if(v->focus_state == FOCUS_DONE) {
        text_if_changed(ui.caption, tr("SESSION COMPLETE"));
        text_if_changed(ui.secondary, tr("Review focus timer"));
    } else {
        snprintf(line, sizeof(line), tr("%dm / %s"), v->recommended_minutes,
                 tr(v->recommendation ? v->recommendation : N_("Focus session")));
        text_if_changed(ui.caption, tr("SUGGESTED SESSION"));
        text_if_changed(ui.secondary, line);
    }
}

static void focus_values(void)
{
    const view_t *v = &ui.view;
    const char *states[] = {tr("READY"), tr("IN FOCUS"), tr("PAUSED"), tr("SESSION COMPLETE")};
    const char *actions[] = {tr("Start session"), tr("Pause"), tr("Resume"), tr("Start again")};
    char buf[72];
    duration(buf, sizeof(buf), v->focus_seconds);
    text_if_changed(ui.value, buf);
    if(ui.reset_armed && lv_tick_elaps(ui.focus_reset_tick) >= 4000) ui.reset_armed = false;
    text_if_changed(ui.tag, ui.reset_armed ? tr("TAP RESET AGAIN TO END") : states[v->focus_state]);
    if(v->focus_state == FOCUS_DONE) snprintf(buf, sizeof(buf), tr_n((unsigned long)v->session_count, "%d SESSION DONE", "%d SESSIONS DONE"), v->session_count);
    else if(v->clock_valid) {
        int finish=(v->hour*3600+v->minute*60+v->second+v->focus_seconds)/60%1440;
        snprintf(buf, sizeof(buf), "%s %02d:%02d", v->focus_state==FOCUS_PAUSED ? tr("IF RESUMED") : tr("FINISH AT"), finish/60, finish%60);
    } else buf[0]=0;
    text_if_changed(ui.extra, buf);
    text_if_changed(ui.primary_text, ui.reset_armed ? tr("Keep session") : actions[v->focus_state]);
    text_if_changed(ui.alternate_text, ui.reset_armed ? tr("Reset?") : tr("Reset"));
    bool active = v->focus_state == FOCUS_RUNNING || v->focus_state == FOCUS_PAUSED;
    const int times[] = {5, 25, 50};
    for(int i = 0; i < 3; ++i) {
        lv_obj_set_state(ui.presets[i], LV_STATE_CHECKED, times[i] == v->focus_preset);
        lv_obj_set_flag(ui.presets[i], LV_OBJ_FLAG_HIDDEN, active);
    }
    lv_obj_set_flag(ui.focus_progress, LV_OBJ_FLAG_HIDDEN, !active);
    lv_obj_set_flag(ui.alternate, LV_OBJ_FLAG_HIDDEN, v->focus_state == FOCUS_IDLE);
    lv_obj_set_width(ui.primary, v->focus_state == FOCUS_IDLE ? 296 : 195);
    int full = v->focus_preset * 60;
    if (active && full > 0) {
        int elapsed = full - v->focus_seconds;
        if (elapsed < 0) elapsed = 0;
        if (elapsed > full) elapsed = full;
        snprintf(buf, sizeof(buf), tr("%d of %d min elapsed"), elapsed / 60, v->focus_preset);
        text_if_changed(ui.focus_progress_text, buf);
        lv_obj_set_width(ui.focus_progress_fill, 278 * elapsed / full);
    }
    int progress = full > 0 ? 360 - v->focus_seconds * 360 / full : 0;
    if(v->focus_state == FOCUS_IDLE) progress = 0;
    if(v->focus_state == FOCUS_DONE) progress = 360;
    if(progress < 0) progress = 0;
    if(progress > 360) progress = 360;
    update_art(progress);
}

static void render_values(void)
{
    const view_t *v = &ui.view;
    char clock[24], buf[96];
    if(v->clock_valid) snprintf(clock, sizeof(clock), "%02d:%02d", v->hour, v->minute);
    else snprintf(clock, sizeof(clock), "--:--");
    if(ui.clock) text_if_changed(ui.clock, clock);
    switch(ui.page) {
        case HOME:
            show_power();
            /* The classic page exists while it is on screen or being revealed. */
            if(ui.glint) home_values();
#if DAYLIGHT_STAGE >= 4
            else if(ui.horizon) horizon_values();
            home_launcher_update(v);
#endif
            break;
        case FOCUS: focus_values(); break;
        case NOTES:
            if(v->memo_state == MEMO_RECORDING) snprintf(buf, sizeof(buf), "%s", tr("Recording"));
            else if(v->memo_state == MEMO_PLAYING) snprintf(buf, sizeof(buf), "%s", tr("Playing note"));
            else if(v->has_memo && v->memo_index) snprintf(buf, sizeof(buf), tr("Note %d of %d"), v->memo_index, v->memo_count);
            else snprintf(buf, sizeof(buf), "%s", v->has_memo ? tr("Saved note") : tr("No notes yet"));
            text_if_changed(ui.value, buf);
            note_capture_values(v);
            text_if_changed(ui.primary_text, v->memo_state == MEMO_RECORDING ? tr("Stop + save") : tr("Record"));
            text_if_changed(ui.alternate_text, v->memo_state == MEMO_PLAYING ? tr("Stop") : tr("Play"));
            disabled(ui.primary, v->memo_state == MEMO_PLAYING ||
                     (v->memo_state == MEMO_IDLE && v->memo_on_sd && !v->memo_sd_ready));
            text_if_changed(ui.caption, v->memo_detail[0] ? tr(v->memo_detail) : v->memo_status[0] ? v->memo_status : tr("Tap Record to begin"));
            disabled(ui.alternate, v->memo_state == MEMO_RECORDING || (!v->has_memo && v->memo_state != MEMO_PLAYING));
            disabled(ui.previous, v->memo_count < 2 || v->memo_state != MEMO_IDLE);
            disabled(ui.next, v->memo_count < 2 || v->memo_state != MEMO_IDLE);
            disabled(ui.delete_button, !v->has_memo || v->memo_state != MEMO_IDLE);
            disabled(ui.latest, v->memo_index >= v->memo_count || v->memo_state != MEMO_IDLE);
            update_art(v->memo_state);
            break;
        case CLOCK:
        case ALARM:
            snprintf(buf, sizeof(buf), "%02d", v->edit_hour);
            text_if_changed(ui.value, buf);
            snprintf(buf, sizeof(buf), "%02d", v->edit_minute);
            text_if_changed(ui.secondary, buf);
            if(ui.page == ALARM) {
                bool changed = alarm_edited(v);
                int64_t now = (int64_t)v->day * 86400 + v->hour * 3600 + v->minute * 60 + v->second;
                int64_t due = model_next_alarm(now, v->edit_hour, v->edit_minute, v->edit_repeat);
                int minutes = due >= now ? (int)((due - now + 59) / 60) : 0;
                if(!v->clock_valid) snprintf(buf,sizeof(buf),"%s",tr("SET LOCAL CLOCK FIRST"));
                else if(!changed && !v->alarm_enabled) snprintf(buf,sizeof(buf),"%s",tr("ALARM OFF"));
                else if(due < 0) snprintf(buf,sizeof(buf),"%s",tr("No upcoming alarm"));
                else snprintf(buf,sizeof(buf),tr("%s %dH %02dM"),changed ? tr("IF SET:") : tr("RINGS IN"),minutes/60,minutes%60);
                text_if_changed(ui.extra, buf);
                text_if_changed(ui.alarm_repeat_text, tr(repeat_names[v->edit_repeat]));
                snprintf(buf, sizeof(buf), tr("Sound %u%%"), (unsigned)v->alarm_volume);
                text_if_changed(ui.alarm_sound_text, v->alarm_volume ? buf : tr("Sound off"));
                select_alarm_sound();
                text_if_changed(ui.primary_text, !changed ? (v->alarm_enabled ? tr("Alarm set") : tr("Turn on")) :
                                v->alarm_enabled ? tr("Save alarm") : tr("Set and enable"));
                disabled(ui.primary, !changed && v->alarm_enabled);
                bool enable_only = !changed && !v->alarm_enabled;
                lv_obj_set_width(ui.primary, enable_only ? 296 : 165);
                lv_obj_set_flag(ui.alternate, LV_OBJ_FLAG_HIDDEN, enable_only);
                text_if_changed(ui.alternate_text, changed ? tr("Revert edits") :
                                v->alarm_enabled ? tr("Turn off") : tr("Alarm off"));
            } else {
                bool saved = ui.awaiting_clock_save && v->clock_valid &&
                             v->edit_hour == v->hour && v->edit_minute == v->minute;
                if(saved && !v->clock_save_error) ui.time_edited = false;
                text_if_changed(ui.primary_text, v->clock_save_error && ui.awaiting_clock_save ?
                                tr("Clock write failed - retry") : saved ? tr("Time saved") : tr("Save time"));
            }
            break;
        case SETTINGS:
            if(ui.cat_page || ui.update_page) break;
            if(ui.standby_page) {
#ifdef CONFIG_DAYLIGHT_EMODOT
                break;
#endif
                text_if_changed(ui.desk_value, v->desk_standby ? tr("On") : tr("Off"));
                text_if_changed(ui.standby_message, v->system_error[0] ? tr(v->system_error) :
                    v->desk_standby && (!v->auto_dim || v->plugged_awake) ? tr("Enable Auto dim and turn off Stay awake.") :
                    tr("Timed sleep uses the next enabled alarm."));
                break;
            }
            disabled(ui.previous, v->brightness <= 20);
            disabled(ui.next, v->brightness >= 100);
            snprintf(buf, sizeof(buf), "%d%%", v->brightness);
            text_if_changed(ui.value, buf);
            text_if_changed(ui.secondary, v->auto_dim ? tr("On") : tr("Off"));
            text_if_changed(ui.awake_value, v->plugged_awake ? tr("On") : tr("Off"));
#ifndef CONFIG_DAYLIGHT_EMODOT
            text_if_changed(ui.desk_value, v->desk_standby ? tr("On") : tr("Off"));
#endif
            break;
#if DAYLIGHT_STAGE >= 4
        case ARCADE: break;
#endif
        case LIBRARY: case PROGRAM: break;
    }
}

static void confirm_discard(int route)
{
    ui_cancel_touch();
    ui.discard_route = route;
    ui.discard_overlay = box(lv_layer_top(), 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.discard_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(ui.discard_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *dialog = box(ui.discard_overlay, 15, 40, 290, 161, KIT_PANEL, 1);
    label(dialog, 14, 14, tr("Discard edits?"), title_font, KIT_PAPER);
    label(dialog, 14, 55, tr("The time hasn't been saved."), body_font, KIT_MUTED);
    button(dialog, 12, 102, 142, 44, KIT_ROYAL, KIT_PAPER, tr("Keep editing"), NAV_KEEP_EDITS, NULL);
    button(dialog, 162, 102, 116, 44, KIT_RAISED, KIT_PAPER, tr("Discard"), NAV_DISCARD_EDITS, NULL);
}

static void confirm_delete(void)
{
    if(ui.delete_overlay) return;
    ui_cancel_touch();
    ui.delete_overlay = box(lv_layer_top(), 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.delete_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(ui.delete_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *dialog = box(ui.delete_overlay, 19, 39, 282, 162, KIT_PANEL, 14);
    label(dialog, 14, 16, tr("Delete this note?"), title_font, KIT_PAPER);
    label(dialog, 14, 54, tr("This erases the recording."), body_font, KIT_MUTED);
    button(dialog, 12, 103, 125, 45, KIT_RAISED, KIT_PAPER, tr("Keep"), NAV_KEEP, NULL);
    button(dialog, 145, 103, 125, 45, KIT_ROYAL, KIT_PAPER, tr("Delete"), NAV_DELETE, NULL);
}

static void confirm_power(action_t action)
{
    if(ui.power_overlay) return;
    ui_cancel_touch();
    bool restart = action == ACT_REBOOT;
    bool timed = action == ACT_SLEEP_UNTIL_ALARM;
    ui.pending_power = action;
    ui.power_overlay = box(lv_layer_top(), 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.power_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(ui.power_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *panel = box(ui.power_overlay, 15, 37, 290, 166, KIT_PANEL, 12);
    label(panel, 14, 14, tr("SYSTEM POWER"), small_font, KIT_SKY);
    label(panel, 13, 36, timed ? tr("Sleep until alarm?") :
          restart ? tr("Restart Daylight?") : tr("Power off CoreS3?"), title_font, KIT_PAPER);
    lv_obj_t *hint = label(panel, 14, 74, timed ? tr("Reset wakes it sooner.") : tr("Active tasks may stop."),
                           body_font, KIT_MUTED);
    if(timed) {
        lv_obj_set_width(hint, 262);
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    }
    button(panel, 12, 108, 127, 44, KIT_RAISED, KIT_PAPER, tr("Cancel"), NAV_CANCEL_POWER, NULL);
    button(panel, 147, 108, 131, 44, KIT_ROYAL, KIT_PAPER, timed ? tr("Sleep") : restart ? tr("Restart") : tr("Power off"),
           NAV_CONFIRM_POWER, NULL);
}

void ui_lock(void)
{
    if(!lock_enabled() || lock_locked()) return;
#if DAYLIGHT_STAGE >= 4
    arcade_pause();
#endif
    ui_cancel_touch();
    if(ui.edge_mark) lv_obj_delete(ui.edge_mark);
    ui.edge_mark = NULL;
#if DAYLIGHT_STAGE >= 4
    voice_shortcut_interrupt();
#endif
    lock_engage();
    lock_refresh(ui.view.clock_valid, ui.view.hour, ui.view.minute, -1);
}

#if DAYLIGHT_STAGE >= 4
bool ui_home_style(int style)
{
    bool kept = home_launcher_set_style(style);
    if(ui.screen && ui.page == HOME) paint_page();
    return kept;
}
void ui_home_for_checks(bool cards)
{
    home_launcher_cards_only(cards);
    if(ui.screen && ui.page == HOME) paint_page();
}
#endif
void ui_language_changed(void)
{
    if(!ui.screen) return;
    close_drawer();
    close_controls();
    paint_page();
}

/* Quick controls: opened, or from them Home. This is what the status icons
   and Settings > System do, and what the side button does on Home. */
void ui_system_controls(void)
{
    lv_display_trigger_activity(NULL);
    if(ui.view.alarm_ringing || ui.alarm_overlay) return;
    /* Locked, the key only brings the light back. */
    if(lock_locked()) return;
    if(ui.discard_overlay) {
        lv_obj_delete(ui.discard_overlay);
        ui.discard_overlay = NULL;
    }
    if(ui.power_overlay) {
        lv_obj_delete(ui.power_overlay);
        ui.power_overlay = NULL;
    }
    if(ui.delete_overlay) {
        lv_obj_delete(ui.delete_overlay);
        ui.delete_overlay = NULL;
    }
    if(ui.offer_overlay) { /* the key answers Later */
        activate(NAV_UPDATE_LATER);
        return;
    }
    if(ui.controls) {
        activate(NAV_HOME);
        return;
    }
    open_controls();
}
/* The side button follows Back, opening Quick controls on uncovered Home. */
void ui_system_button(void)
{
    lv_display_trigger_activity(NULL);
    if(ui.view.alarm_ringing || ui.alarm_overlay || lock_locked()) return;
#if DAYLIGHT_STAGE >= 4
    voice_shortcut_bezel_cancel();
#endif
    ui_cancel_touch();
    activate(NAV_SIDE_BUTTON);
}

static bool bezel_navigation_blocked(void)
{
    if(ui.power_overlay || ui.delete_overlay || ui.discard_overlay || ui.offer_overlay ||
       ui.time_pad || ui.brightness_panel || ui.alarm_sound_panel || ui.choice_panel || keyboard_is_open()) return true;
#if DAYLIGHT_STAGE >= 4
    if(ui.page == HOME && home_launcher_editing()) return true;
#endif
    return false;
}

#if DAYLIGHT_STAGE >= 4
static void open_from_bezel_voice(uint8_t id)
{
    if(!lock_locked() && !ui.view.alarm_ringing && !ui.alarm_overlay &&
       !ui.time_edited && !bezel_navigation_blocked()) resume_or_open(id);
}
#endif

static void bezel_action_taken(bezel_action_t action)
{
#if DAYLIGHT_STAGE >= 4
    if(action == BEZEL_VOICE_CANCEL) {
        voice_shortcut_bezel_cancel();
        return;
    }
    if(action == BEZEL_VOICE_END) {
        voice_shortcut_bezel_release();
        return;
    }
#endif
    if(ui.view.alarm_ringing || ui.alarm_overlay || lock_locked()) return;
    if(action == BEZEL_BACK) {
        activate(NAV_BACK);
        return;
    }
    if(action == BEZEL_QUIETER || action == BEZEL_LOUDER) {
        if(ui.time_pad && !ui.controls && !ui.drawer) return;
        int next = ui.view.volume + (action == BEZEL_QUIETER ? -10 : 10);
        if(next < 0) next = 0;
        if(next > 100) next = 100;
        if(next == ui.view.volume) return;
        activate(action == BEZEL_QUIETER ? ACT_VOLUME_DOWN : ACT_VOLUME_UP);
        if(!ui.controls) {
            char line[64];
            snprintf(line, sizeof(line), "%s  %d%%", tr("Speaker volume"), next);
            toast_show(TOAST_NOTE, line);
        }
        return;
    }
    if(bezel_navigation_blocked()) return;
#ifdef CONFIG_DAYLIGHT_EMODOT
    if(action == BEZEL_CONTROLS) {
        ui_system_controls();
        return;
    }
#endif
    if(action == BEZEL_HOME && ui.time_edited && (ui.page == CLOCK || ui.page == ALARM)) {
        confirm_discard(NAV_HOME);
        return;
    }
#if DAYLIGHT_STAGE >= 4
    if(action == BEZEL_VOICE) {
        // Leave the touch surface and speaker free for the hold-to-talk overlay.
        if(ui.page==ARCADE) arcade_pause();
        if(!ui.time_edited) voice_shortcut_bezel_begin(open_from_bezel_voice);
        return;
    }
#endif
    if(action == BEZEL_HOME) activate(NAV_HOME);
    if(action == BEZEL_SWITCH) activate(NAV_SWITCHER);
}

static void alarm_alert(void)
{
#if DAYLIGHT_STAGE >= 4
    if(ui.view.alarm_ringing && !ui.alarm_overlay) voice_shortcut_interrupt();
#endif
    if(!ui.view.alarm_ringing) {
        if(ui.alarm_overlay) {
            lv_obj_delete(ui.alarm_overlay);
            ui.alarm_overlay = NULL;
        }
        return;
    }
    if(ui.alarm_overlay) return;
#if DAYLIGHT_STAGE >= 4
    arcade_pause();
#endif
    ui_cancel_touch();
    ui.alarm_overlay = box(lv_layer_top(), 0, 0, 320, 240, KIT_INK, 0);
    lv_obj_set_style_bg_opa(ui.alarm_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(ui.alarm_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *panel = box(ui.alarm_overlay, 22, 24, 276, 192, KIT_ROYAL, 14);
    lv_obj_t *title = label(panel, 17, 17, tr("DAILY ALARM"), small_font, KIT_PAPER);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    char time[24];
    snprintf(time, sizeof(time), "%02d:%02d", ui.view.alarm_hour, ui.view.alarm_minute);
    label(panel, 14, 46, time, value_font, KIT_PAPER);
    art(panel, 203, 43, 58, 46, ART_BELL);
    button(panel, 15, 128, 246, 47, KIT_PAPER, KIT_INK, tr("Dismiss alarm"), ACT_ALARM_DISMISS, NULL);
}

#if DAYLIGHT_STAGE >= 4
static void refresh_duration(lv_event_t *event)
{
    static uint32_t start;
    if(lv_event_get_code(event)==LV_EVENT_REFR_START)start=lv_tick_get();
    else programs_frame(lv_tick_elaps(start));
}
#endif
/* The status icons follow the radios the moment they change, and a link
   made or lost is said in a line, unless the radio's own app is showing it. */
static void radios_changed(unsigned which, void *user)
{
    (void)which;
    (void)user;
    static status_icons_t before;
    status_icons_t now = status_icons_read();
    status_icons_refresh();
    bool joined = now.wifi >= RADIO_WIFI_WEAK && now.wifi <= RADIO_WIFI_STRONG;
    bool was_joined = before.wifi >= RADIO_WIFI_WEAK && before.wifi <= RADIO_WIFI_STRONG;
    bool linked = now.bluetooth == RADIO_BT_LINKED, was_linked = before.bluetooth == RADIO_BT_LINKED;
    before = now;
#ifndef CONFIG_DAYLIGHT_EMODOT
    if(joined) look_for_update();
#endif
    unsigned showing = ui.page == PROGRAM ? ui.active_id : 0;
    if(joined != was_joined && showing != 71) toast_show(joined ? TOAST_NOTE : TOAST_WARN, joined ? tr("Wi-Fi connected") : tr("Wi-Fi disconnected"));
    if(linked != was_linked && showing != 73)
        toast_show(linked ? TOAST_NOTE : TOAST_WARN, linked ? tr("Bluetooth connected") : tr("Bluetooth disconnected"));
}
#ifdef ESP_PLATFORM
/* A card put in, taken out or refused is said in a line, once the device is up. */
static void card_changed(unsigned which, void *user)
{
    (void)which;
    (void)user;
    static sd_state_t before = SD_UNKNOWN;
    sd_info_t card;
    sd_card_status(&card);
    sd_state_t was = before;
    before = card.state;
    if(card.state == was || was == SD_UNKNOWN || ui.view.uptime_seconds < 8) return;
    if(card.state == SD_MOUNTED) toast_show(TOAST_NOTE, tr("SD card ready"));
    else if(card.state == SD_EJECTED) toast_show(TOAST_NOTE, tr("SD card can be taken out"));
    else if(card.state == SD_ABSENT && was == SD_MOUNTED) toast_show(TOAST_WARN, tr("SD card taken out"));
    else if(card.state == SD_UNSUPPORTED || card.state == SD_FAULT) toast_show(TOAST_WARN, card.detail[0] ? tr(card.detail) : tr("SD card cannot be read"));
}
#endif
static void job_told(const char *text, bool trouble) { toast_show(trouble ? TOAST_WARN : TOAST_NOTE, text); }
static void jobs_moved(void) { toast_working(worker_backlog() > 0); }
/* The battery says so once when it reaches 15% and again at 5%. */
static void battery_news(int percent, bool charging)
{
    static int before = 101;
    if(percent < 0) return;
    static const int marks[] = {15, 5};
    for(unsigned i = 0; i < 2 && !charging; ++i)
        if(before > marks[i] && percent <= marks[i]) {
            char line[96];
#if DAYLIGHT_STAGE >= 4
            if (ui.page==ARCADE) arcade_pause();
#endif
#ifdef CONFIG_DAYLIGHT_EMODOT
            if (percent < 5) snprintf(line, sizeof(line), "%s", tr("Low battery. Connect power"));
            else
#endif
            snprintf(line, sizeof(line), tr("Battery %d%%: connect a charger"), percent);
            toast_show(TOAST_WARN, line);
            break;
        }
    before = charging ? 101 : percent;
}

/* ---- a stroke from the left edge goes Back ---- */
enum { EDGE_MARK_W = 24, EDGE_MARK_H = 46 };
static bool edge_begin(void)
{
    if(ui.alarm_overlay || ui.view.alarm_ringing || ui.power_overlay || ui.discard_overlay || ui.delete_overlay || ui.offer_overlay) return false;
    if(keyboard_is_open() || lock_locked()) return false;
#if DAYLIGHT_STAGE >= 4
    // A throw, wire or gem swipe can start at the very edge of the game.
    if(ui.page == ARCADE && !ui.controls && !ui.drawer) return false;
#endif
    /* On Home there is nowhere to go back to, unless something lies over it. */
    return ui.drawer || ui.controls || ui.page != HOME;
}
/* A tab comes out of the edge under the finger, and lights when letting go will go Back. */
static void edge_track(int out, int y, bool far)
{
    if(!ui.edge_mark) {
        ui.edge_mark = box(lv_layer_sys(), -EDGE_MARK_W, 0, EDGE_MARK_W, EDGE_MARK_H, KIT_RAISED, 1);
        centred(ui.edge_mark, "<", body_font, KIT_PAPER);
    }
    int shown = out <= 0 ? 0 : out * EDGE_MARK_W / 60;
    if(shown > EDGE_MARK_W) shown = EDGE_MARK_W;
    int top = y - EDGE_MARK_H / 2;
    if(top < 44) top = 44;
    if(top > 240 - EDGE_MARK_H - 4) top = 240 - EDGE_MARK_H - 4;
    lv_obj_set_pos(ui.edge_mark, shown - EDGE_MARK_W, top);
    lv_obj_set_style_bg_color(ui.edge_mark, colour(far ? KIT_ROYAL : KIT_RAISED), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(ui.edge_mark, 0), colour(far ? KIT_YELLOW : KIT_PAPER), 0);
}
static void edge_end(bool far)
{
    if(ui.edge_mark) lv_obj_delete(ui.edge_mark);
    ui.edge_mark = NULL;
    if(far && edge_begin()) activate(NAV_BACK);
}

void ui_init(void (*dispatch)(action_t))
{
    static const ui_edge_t edge = {edge_begin, edge_track, edge_end};
    ui_touch_edge(&edge);
    ui_touch_on_bezel(bezel_action_taken);
    ui.dispatch = dispatch;
    events_watch(EVENT_WIFI | EVENT_BLUETOOTH, radios_changed, NULL);
    events_watch(EVENT_UPDATE, update_changed, NULL);
    worker_attend(job_told, jobs_moved);
#ifdef ESP_PLATFORM
    events_watch(EVENT_CARD, card_changed, NULL);
#endif
#if DAYLIGHT_STAGE >= 4
    lv_display_add_event_cb(lv_display_get_default(),refresh_duration,LV_EVENT_REFR_START,NULL);
    lv_display_add_event_cb(lv_display_get_default(),refresh_duration,LV_EVENT_REFR_READY,NULL);
#endif
    ui.page = HOME;
    ui.screen = lv_screen_active();
    lv_obj_remove_style_all(ui.screen);
    lv_obj_set_style_bg_opa(ui.screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.screen, colour(KIT_INK), 0);
    lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
    paint_page();
}

void ui_render(const view_t *view)
{
    ui.view = *view;
#if DAYLIGHT_STAGE >= 4
    hatch_set_day(view->clock_valid ? view->day : -1);
    programs_update(view);
#endif
    ui.loaded = true;
    /* A kept app gives its memory back when internal memory runs short. */
    if(ui.kept.content && view->heap_kb > 0 && view->heap_kb < KEPT_NEEDS_KB) drop_kept();
    render_values();
    const power_state_t *power = &view->power;
    bool measured = power->present == BATTERY_PRESENT && power->battery_pct >= 0 && power->battery_pct <= 100;
    status_icons_power(measured ? power->battery_pct : -1, power->charge == CHARGE_CHARGING,
                       (power->source == POWER_USB || power->usb_host) ? PLUG_COMPUTER :
                       power->source == POWER_EXTERNAL ? PLUG_POWER : PLUG_NONE);
    battery_news(measured ? power->battery_pct : -1, power->charge == CHARGE_CHARGING ||
#ifdef CONFIG_DAYLIGHT_EMODOT
                 power->source == POWER_USB || power->source == POWER_EXTERNAL);
#else
                 power->source != POWER_BATTERY);
#endif
    status_icons_refresh();
    controls_values();
    alarm_alert();
    lock_refresh(view->clock_valid, view->hour, view->minute, measured ? power->battery_pct : -1);
    cat_world(&(cat_world_t){.uptime_s = view->uptime_seconds, .clock_valid = view->clock_valid, .hour = view->hour, .minute = view->minute,
                             .focus = view->focus_state == FOCUS_RUNNING, .alarm = view->alarm_ringing,
                             .audio = view->memo_state != MEMO_IDLE
#if DAYLIGHT_STAGE >= 4
                                      // Leave the speaker free for the Focus completion chime.
                                      || (view->focus_state == FOCUS_RUNNING && view->focus_seconds <= 3)
#endif
    });
#ifdef CONFIG_DAYLIGHT_EMODOT
    look_for_update();
#endif
    offer_update();
    if(ui.page != HOME || !ui.glint || ui.controls || ui.drawer || ui.alarm_overlay || ui.delete_overlay || ui.offer_overlay) return;
    uint32_t idle = lv_display_get_inactive_time(NULL);
    bool external = view->power.source == POWER_USB || view->power.source == POWER_EXTERNAL;
    bool dims = standby_dims(ui.view.auto_dim, ui.view.plugged_awake, external);
    if(dims && idle >= 60000) return;
    bool slow = idle >= 12000 && (!external || !dims);
    if(lv_tick_elaps(ui.glint_tick) >= (slow ? 4000u : 1000u)) {
        ui.glint_tick = lv_tick_get();
        ui.glint_phase = (ui.glint_phase + 1) % 4;
        lv_obj_invalidate(ui.glint);
    }
}

#if DAYLIGHT_STAGE >= 4
/* Called with the display lock. Drive the same entry points as a Library tap. */
bool ui_check_launch(unsigned id)
{
    if(ui.view.alarm_ringing || ui.view.memo_state!=MEMO_IDLE || !library_available(id)) return false;
    close_drawer();
    close_controls();
    drop_kept();
    ui.qualifying = true;
    launch_program((uint8_t)id);
    ui.qualifying = false;
    if(ui.page==PROGRAM) {
        if(ui.mounted_id!=id || !lv_obj_get_child_count(ui.screen))return false;
        lv_obj_t *content=lv_obj_get_child(ui.screen,-1);
        return content && lv_obj_get_child_count(content)>0;
    }
    return current_program() == id;
}

#if DAYLIGHT_STAGE >= 4 && defined(ESP_PLATFORM)
// Visit diagnostics are limited to the same foreground controls available
// on an unlocked screen. Neither pairing data nor device IDs are exported.
bool ui_check_visit(const char *cmd,char *reply,size_t size)
{
    if(lock_locked())return false;
    if(!strcmp(cmd,"status")) { visits_report(reply,size); return true; }
    if(!cat_enabled() || ui.view.alarm_ringing || ui.view.memo_state!=MEMO_IDLE ||
       ui.alarm_overlay || ui.offer_overlay || ui.controls || ui.drawer ||
       ui.power_overlay || ui.discard_overlay || ui.delete_overlay)return false;
    lv_indev_t *ptr=lv_indev_get_next(NULL);
    while(ptr && lv_indev_get_type(ptr)!=LV_INDEV_TYPE_POINTER)ptr=lv_indev_get_next(ptr);
    if(!ptr || !ui_check_pointer_idle(ptr))return false;
    lv_point_t at;
    bool meet=!strcmp(cmd,"meet");
    bool toggle=!strcmp(cmd,"enable") || !strcmp(cmd,"disable");
    if(meet || toggle || !strcmp(cmd,"now")) {
        if(visits_linked()==meet || (toggle && visits_enabled()==!strcmp(cmd,"enable")) ||
           (!toggle && !meet && !visits_enabled()) || visits_active() || visits_finding() ||
           visits_asking() || visits_waiting() || !ui_check_launch(2))return false;
        activate(NAV_CAT);
        activate(NAV_VISITS);
        at=toggle?(lv_point_t){94,201}:(lv_point_t){150,meet?189:139};
    } else if(!strcmp(cmd,"invite")) {
        if(!ui_visits_ready() || !visits_available() || !ui.horizon || !ui.invite_visible)return false;
        at=(lv_point_t){284,209};
    } else if(!strcmp(cmd,"allow") || !strcmp(cmd,"decline")) {
        if(!ui_visits_ready() || !visits_asking())return false;
        at=(lv_point_t){!strcmp(cmd,"allow")?230:88,home_launcher_scenic()?136:152};
    } else {
        if(!ui_visits_ready() || !visits_active())return false;
        bool scenic=home_launcher_scenic();
        if(visits_away() || !strcmp(cmd,"cheer")) {
            if(visits_away() && strcmp(cmd,"bell"))return false;
            at=scenic?(lv_point_t){160,156}:(lv_point_t){242,97};
        } else if(!strcmp(cmd,"guest") || !strcmp(cmd,"resident")) {
            bool guest=!strcmp(cmd,"guest");
            at=scenic?(lv_point_t){guest?82:238,155}:(lv_point_t){guest?201:283,96};
        } else {
            const char *care[]={"feed","play","pet","brush","nap"};
            int i=0;
            while(i<CAT_ACTIONS && strcmp(cmd,care[i]))i++;
            if(i==CAT_ACTIONS)return false;
            at=(lv_point_t){40+60*i,scenic?210:186};
        }
    }
    lv_obj_update_layout(lv_screen_active());
    if(!ui_check_pointer_stroke(ptr,at,at))return false;
    if(toggle)activate(NAV_HOME);
    visits_report(reply,size);
    return true;
}

bool ui_check_duel(const char *cmd, char *reply, size_t size)
{
    if(lock_locked() || ui.view.alarm_ringing || ui.alarm_overlay || ui.offer_overlay ||
       ui.controls || ui.drawer || ui.power_overlay || ui.discard_overlay || ui.delete_overlay) return false;
    if (!strncmp(cmd,"open ",5)) {
        if (cmd[5]<'0' || cmd[5]>'9' || cmd[6] || !ui_check_launch(1)) return false;
        open_home_tile(ARCADE_FIRST+cmd[5]-'0');
    }
    return ui.page==ARCADE && arcade_check(cmd,reply,size);
}
#endif

/* Deliver the same short-click event LVGL emits after a qualified finger tap.
   The host simulator covers the input driver's physical press/release sequence. */
static bool check_tap(lv_obj_t *obj)
{
    return obj && !lv_obj_has_state(obj, LV_STATE_DISABLED) &&
           lv_obj_send_event(obj, LV_EVENT_SHORT_CLICKED, NULL) != LV_RESULT_INVALID;
}

static bool check_editor(bool with_controls)
{
    if(!check_tap(lv_obj_get_parent(ui.value)) || !ui.time_pad) return false;
    lv_obj_t *pad = ui.time_pad;
    if(!lv_obj_has_state(ui.digits[3], LV_STATE_DISABLED) ||
       !check_tap(ui.digits[2]) || !lv_obj_has_state(ui.digits[4], LV_STATE_DISABLED) ||
       !check_tap(ui.digits[3]) || !check_tap(ui.digits[5]) || !check_tap(ui.digits[9]) ||
       strcmp(lv_label_get_text(ui.typed), "23:59") != 0) return false;
    if(with_controls) {
        ui_system_controls();
        if(!ui.controls) return false;
        /* Back deletes its event target, so validate the resulting view. */
        check_tap(lv_obj_get_child(ui.controls, 0));
        if(ui.controls || ui.time_pad != pad || strcmp(lv_label_get_text(ui.typed), "23:59")) return false;
    }
    check_tap(lv_obj_get_child(pad, 0));
    return !ui.time_pad;
}

static int internal_free(void)
{
#ifdef ESP_PLATFORM
    return (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return 0;
#endif
}
bool ui_check_core(char *summary, size_t cap)
{
    int kept_bytes = 0;
    if(!summary || !cap) return false;
    if(ui.page != HOME || ui.controls || ui.drawer || ui.alarm_overlay ||
       ui.view.alarm_ringing || ui.view.memo_state != MEMO_IDLE) {
        snprintf(summary, cap, "Home and idle audio required");
        return false;
    }
    const char *stage = "Home and switcher";
    check_tap(lv_obj_get_child(ui.screen, 0));
    if(!ui.drawer) goto done;
    check_tap(lv_obj_get_child(ui.drawer, 0));
    if(ui.drawer) goto done;

    /* Through the touch driver: on a dimmed display the first touch on the
       wordmark only wakes, and the next one opens the switcher. */
    stage = "Touch while dimmed";
    lv_indev_t *pointer = lv_indev_get_next(NULL);
    while(pointer && lv_indev_get_type(pointer) != LV_INDEV_TYPE_POINTER) pointer = lv_indev_get_next(pointer);
    lv_obj_update_layout(ui.screen);
    unsigned wakes = ui_touch_wakes();
    bool woke = pointer && ui_check_pointer_wake(pointer, (lv_point_t){60, 20}) && !ui.drawer;
    bool opened = woke && ui_check_pointer_stroke(pointer, (lv_point_t){60, 20}, (lv_point_t){60, 20}) &&
                  ui.drawer && ui_touch_wakes() == wakes + 1;
    if(!opened) goto done;
    close_drawer();

    /* A stroke from the left edge goes Back; half a stroke does not. */
    stage = "Edge stroke";
    if(!ui_check_launch(2) || ui.page != SETTINGS) goto done;
    lv_obj_update_layout(ui.screen);
    if(!ui_check_pointer_stroke(pointer, (lv_point_t){4, 130}, (lv_point_t){48, 132}) || ui.page != SETTINGS || ui.edge_mark) goto done;
    if(!ui_check_pointer_stroke(pointer, (lv_point_t){4, 130}, (lv_point_t){120, 133}) || ui.page == SETTINGS || ui.edge_mark) goto done;

    /* An app left for Home waits out of sight and returns as it was. Back closes it. */
    stage = "App resume";
    {
        unsigned app = apps_host(41) ? 41 : 21;
        activate(NAV_HOME);
        int before = internal_free();
        resume_or_open(app);
        lv_obj_t *page = ui.content;
        if(ui.mounted_id != app || !page) goto done;
        activate(NAV_HOME);
        lv_obj_update_layout(ui.screen);
        if(ui.page != HOME || ui_kept_app() != app || lv_obj_get_parent(page) != lv_layer_bottom()) goto done;
        kept_bytes = before - internal_free();
        resume_or_open(app);
        if(ui.content != page || ui_kept_app() || lv_obj_get_parent(page) != ui.screen ||
           lv_obj_has_flag(page, LV_OBJ_FLAG_HIDDEN)) goto done;
        activate(NAV_BACK);
        if(ui.page == PROGRAM || ui_kept_app() || ui.mounted) goto done;
        resume_or_open(app);
        activate(NAV_HOME);
        if(ui_kept_app() != app) goto done;
        ui_release_kept();
        if(ui_kept_app()) goto done;
    }

    stage = "Settings";
    if(!ui_check_launch(2) || lv_obj_has_state(ui.previous, LV_STATE_DISABLED) != (ui.view.brightness <= 20) ||
       lv_obj_has_state(ui.next, LV_STATE_DISABLED) != (ui.view.brightness >= 100)) goto done;

    brightness_levels();
    if(!ui.brightness_panel) goto done;
    check_tap(lv_obj_get_child(ui.brightness_panel, 0));
    if(ui.brightness_panel) goto done;

    stage = "Scroll Settings and return from Standby";
    lv_obj_update_layout(ui.screen);
    if (!ui_check_pointer_stroke(pointer, (lv_point_t){150, 184}, (lv_point_t){150, 78}) ||
        !ui.settings_list || lv_obj_get_scroll_y(ui.settings_list) < 40) goto done;
    lv_obj_t *standby_row = lv_obj_get_parent(ui.desk_value);
    lv_obj_scroll_to_view(standby_row, LV_ANIM_OFF);
    lv_obj_update_layout(ui.screen);
    int32_t place = lv_obj_get_scroll_y(ui.settings_list);
    lv_area_t row;
    lv_obj_get_coords(standby_row, &row);
    lv_point_t at = {150, (row.y1 + row.y2) / 2};
    if (!ui_check_pointer_stroke(pointer, at, at) || !ui.standby_page ||
        !ui_check_pointer_stroke(pointer, (lv_point_t){27, 21}, (lv_point_t){27, 21}) ||
        !ui.settings_list || lv_obj_get_scroll_y(ui.settings_list) != place) goto done;

    stage = "Language selection and cancel";
    lang_t before_language = lang();
    activate(NAV_LANGUAGE);
    if (!ui.choice_panel) goto done;
    check_tap(lv_obj_get_child(ui.choice_panel, 0));
    if (ui.choice_panel || lang() != before_language) goto done;
    stage = "Clock keypad and quick controls";
    if(!ui_check_launch(11) || !check_editor(true)) goto done;
    activate(NAV_CLOCK_SYNC);
    if(ui.mounted_id != CLOCK_SYNC) goto done;
    activate(NAV_BACK);
    if(ui.page != CLOCK) goto done;

    stage = "Daily Alarm keypad";
    if(!ui_check_launch(12) || !check_editor(false) || !ui.extra || !*lv_label_get_text(ui.extra)) goto done;

    int before_repeat = ui.view.edit_repeat;
    check_tap(lv_obj_get_parent(ui.alarm_repeat_text));
    if (!ui.choice_panel) goto done;
    check_tap(lv_obj_get_child(ui.choice_panel, 0));
    if (ui.choice_panel || ui.view.edit_repeat != before_repeat) goto done;

    stage = "Focus Timer";
    if(!ui_check_launch(13) || !ui.primary || !ui.presets[1] || !ui.extra || (ui.view.clock_valid && !*lv_label_get_text(ui.extra))) goto done;
    if(ui.view.focus_state == FOCUS_RUNNING || ui.view.focus_state == FOCUS_PAUSED) {
        check_tap(ui.alternate);
        if(!ui.reset_armed || strcmp(lv_label_get_text(ui.alternate_text), tr("Reset?"))) goto done;
    } else if(lv_obj_has_state(ui.presets[1], LV_STATE_DISABLED)) goto done;

    stage = "Voice Notes";
    if(!ui_check_launch(51) || !ui.latest || lv_obj_has_state(ui.latest, LV_STATE_DISABLED) != (ui.view.memo_index >= ui.view.memo_count) || lv_obj_has_state(ui.alternate, LV_STATE_DISABLED) == ui.view.has_memo ||
       lv_obj_has_state(ui.previous, LV_STATE_DISABLED) != (ui.view.memo_count < 2)) goto done;
    if(ui.view.has_memo) {
        check_tap(ui.delete_button);
        if(!ui.delete_overlay) goto done;
        lv_obj_t *dialog = lv_obj_get_child(ui.delete_overlay, 0);
        /* Keep is the first of the two buttons following title and explanation. */
        check_tap(lv_obj_get_child(dialog, 2));
        if(ui.delete_overlay) goto done;
    }
    stage = NULL;

done:
    if(ui.delete_overlay) { lv_obj_delete(ui.delete_overlay); ui.delete_overlay = NULL; }
    close_drawer();
    close_controls();
    if(ui.time_pad) { lv_obj_delete(ui.time_pad); ui.time_pad = NULL; }
    activate(NAV_HOME);
    lv_obj_update_layout(ui.screen);
    if(stage) snprintf(summary, cap, "%s", stage);
    else snprintf(summary, cap, "Home drawer, wake touch, edge stroke, app resume (waiting app holds %d bytes), display limits, "
                  "clock/alarm typing, volume overlay, focus controls, memo selection passed", kept_bytes);
    return !stage;
}
#endif
