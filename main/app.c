#include "board.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "emodot.h"
#include "arcade.h"
#endif
#include "netupdate.h"
#include "cat_voice.h"
#include "lang.h"
#include "cat.h"
#include "update.h"
#include "toast.h"
#include "crashlog.h"
#include "settings.h"
#include "events.h"
#include "wifi_service.h"
#include "console.h"
#include "diagnostics.h"
#include "memos.h"
#include "files_app.h"
#include "os_stage.h"
#if DAYLIGHT_STAGE >= 3
#include "guest_app.h"
#endif
#include "model.h"
#include "store.h"
#include "ui.h"
#include "touch_input.h"
#include "standby.h"
#include "io_wake.h"
#include "worker.h"
#if DAYLIGHT_STAGE >= 4
#include "ble_service.h"
#include "programs.h"
#include "voice_shortcut_app.h"
#endif
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lvgl.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>

typedef struct { action_t action; bool usb, wake; int hour, minute; } input_t;
static QueueHandle_t inputs;
static lv_indev_t *touch_pointer;
static model_t model;
static uint64_t next_clock_ms, clock_anchor_ms;
static int64_t clock_anchor = -1;
static uint32_t peripherals;
static uint32_t first_paint_ms;
static uint32_t touch_actions;
static bool power_key_ready;
static uint32_t power_clicks;
static uint64_t alarm_timeout_ms;

static void start_daily_alarm(uint64_t now)
{
    alarm_timeout_ms = now + MEMOS_ALARM_TIMEOUT_MS;
    memos_alarm_start(model.view.alarm_volume);
}

static void stop_daily_alarm(void)
{
    alarm_timeout_ms = 0;
    memos_alarm_cancel();
}

/* A service posted an event: wake the main loop, once per delivery. */
static atomic_bool wake_queued;
static void wake_for_events(void)
{
    if (atomic_exchange(&wake_queued, true)) return;
    input_t wake = {.wake = true};
    if (xQueueSend(inputs, &wake, 0) != pdPASS) atomic_store(&wake_queued, false);
}
static void wake_for_io(BaseType_t *yield)
{
    input_t wake = {.wake = true};
    xQueueSendFromISR(inputs, &wake, yield);
}
/* A touch landed on the dimmed display: brighten it now, not at the next tick. */
static atomic_bool brighten;
static void wake_display(void)
{
    atomic_store(&brighten, true);
    input_t wake = {.wake = true};
    xQueueSend(inputs, &wake, 0);
}
static uint64_t millis(void) { return (uint64_t)esp_timer_get_time() / 1000; }
static int64_t wall_time(uint64_t now)
{
    return clock_anchor < 0 ? -1 : clock_anchor + (int64_t)((now - clock_anchor_ms) / 1000);
}
static void update_clock(uint64_t now, bool force)
{
    if (force || now >= next_clock_ms) {
        int64_t epoch;
        if (board_rtc_epoch(&epoch)) { clock_anchor = epoch; clock_anchor_ms = now; }
        else clock_anchor = -1;
        next_clock_ms = now + (clock_anchor < 0 ? 5000 : 30000);
    }
    int64_t epoch = wall_time(now);
    model.view.clock_valid = epoch >= 0;
    if (epoch >= 0) {
        model.view.hour = epoch / 3600 % 24;
        model.view.minute = epoch / 60 % 60;
        model.view.second = epoch % 60;
        model.view.day = (int32_t)(epoch / 86400);
    }
}

/* The cat's sounds are made on the audio worker; one is dropped when the
   speaker is busy with something else. */
static void cat_speaks(cat_says_t sound, cat_volume_t volume)
{
    memos_short_sound(cat_voice_block, cat_voice_request(sound, volume));
}

static void on_touch(action_t action)
{
    input_t e = {.action=action};
    if (xQueueSend(inputs, &e, 0) != pdPASS) ESP_LOGW("daylight", "Input queue full");
}
static void on_display_press(lv_event_t *event)
{
    (void)event;
    // Wake the controller immediately even if the touched area has no button action.
    on_touch(ACT_NONE);
}
static void on_usb(int hour, int minute)
{
    input_t e = {.usb=true,.hour=hour,.minute=minute};
    xQueueSend(inputs, &e, pdMS_TO_TICKS(150));
}

static void request_power(bool restart)
{
    const char *error = NULL;
    if (files_app_busy()) {
        error = N_("Finish or cancel the file operation");
    } else if (!memos_prepare_shutdown()) {
        error = N_("Audio busy or note could not be saved");
    } else {
        uint64_t now = millis();
        if (!store_save(&model, now, wall_time(now)) || !settings_flush()) error = N_("Could not save settings");
        else if (restart) esp_restart();
        else if (!board_power_off()) error = N_("Power controller did not respond");
        else {
            vTaskDelay(pdMS_TO_TICKS(1000));
            error = N_("Device is still powered");
        }
        memos_cancel_shutdown();
    }
    snprintf(model.view.system_error, sizeof(model.view.system_error), "%s", error ? error : N_("Restart failed"));
}

static bool radio_idle(void)
{
#if DAYLIGHT_STAGE >= 4
    return dl_radio_owner() == DL_RADIO_FREE;
#else
    return false;
#endif
}

static bool timed_sleep_busy(const view_t *v)
{
    if (v->focus_state == FOCUS_RUNNING || v->memo_state != MEMO_IDLE || files_app_busy() ||
        netupdate_busy() || update_on_trial() || worker_backlog() || console_busy()) return true;
#if DAYLIGHT_STAGE >= 4
    if (!board_display_lock(30)) return true;
    bool timing = programs_timer_active();
    board_display_unlock();
    return timing;
#else
    return false;
#endif
}

static void sleep_until_alarm(uint64_t now)
{
    const view_t *v = &model.view;
    int64_t time = wall_time(now);
    int64_t due = v->alarm_enabled && v->clock_valid ?
                  model_next_alarm(time, v->alarm_hour, v->alarm_minute, v->alarm_repeat) : -1;
    const char *error;
    if (due < 0) error = N_("Set the clock and turn an alarm on");
    else if (!board_is_cores3se()) error = N_("Timed sleep is for the CoreS3 SE");
    else if (v->power.usb_host || usb_serial_jtag_is_connected()) error = N_("Use a wall charger or battery");
    else if (v->power.source != POWER_EXTERNAL && v->power.source != POWER_BATTERY)
        error = N_("Connect power before timed sleep");
    else if (timed_sleep_busy(v)) error = N_("Finish active work before timed sleep");
    else if (!radio_idle()) error = N_("Turn off Wi-Fi and Bluetooth first");
    else if (!memos_prepare_shutdown()) error = N_("Audio busy or note could not be saved");
    else {
        standby_allow_sleep(false);
        bool armed = false;
        if (store_save(&model, now, time)) {
            io_wake_stop();
            armed = standby_arm_alarm(due);
        }
        if (armed) {
            standby_show(SCREEN_OFF, v->brightness);
            esp_deep_sleep_try_to_start();
            standby_cancel_alarm();
            standby_show(SCREEN_LIT, v->brightness);
        }
        error = N_("Could not arm the wake alarm");
        if (v->desk_standby && !crashlog_safe_start()) io_wake_init(wake_for_io);
        memos_cancel_shutdown();
    }
    snprintf(model.view.system_error, sizeof(model.view.system_error), "%s", error);
}

static bool apply(input_t e, uint64_t now)
{
    if (e.usb) {
        if (e.hour >= 0) {
            bool ok = board_set_clock(e.hour, e.minute);
            update_clock(now, true);
            puts(ok ? "DL OK clock" : "DL ERR RTC write");
            return ok;
        }
        if (e.hour == -4) {
            /* "clock YYYY-MM-DD HH:MM:SS": the date as well, in seconds since the first of January 2000. */
            bool ok = board_set_rtc_epoch(946684800LL + e.minute);
            update_clock(now, true);
            puts(ok ? "DL OK clock" : "DL ERR RTC write");
            return ok;
        }
        if (e.hour == -2) {
            /* "awake", "awake on", "awake off": the Stay awake setting. */
            bool changed = e.minute >= 0 && model.view.plugged_awake != (e.minute == 1);
            if (changed) model.view.plugged_awake = e.minute == 1;
            bool plugged = model.view.power.source == POWER_USB || model.view.power.source == POWER_EXTERNAL;
            printf("DL AWAKE setting=%d auto_dim=%d plugged=%d dims=%d\n", model.view.plugged_awake, model.view.auto_dim, plugged,
                   standby_dims(model.view.auto_dim, model.view.plugged_awake, plugged));
            return changed;
        }
        if (e.hour == -3) {
            /* "lang", "lang en", "lang ru": the language of the screen. */
            bool changed = e.minute >= 0 && lang() != (lang_t)e.minute;
            if (changed && board_display_lock(2000)) {
                lang_set((lang_t)e.minute);
                ui_language_changed();
                board_display_unlock();
            }
            printf("DL LANG %s\n", lang() == LANG_RUSSIAN ? "ru" : "en");
            return false;
        }
        const view_t *v = &model.view;
#ifdef CONFIG_DAYLIGHT_EMODOT
        char panel_stats[112];
        emodot_touch_stats(panel_stats, sizeof(panel_stats));
#endif
        printf("DL STATUS app=%s version=%s uptime=%" PRIu32
#ifdef CONFIG_DAYLIGHT_EMODOT
               " display=360x360 viewport=288x216 backlight_duty=%u battery_mv=%d last_detached_mv=%d %s"
#else
               " display=320x240"
#endif
               " ui_ready_ms=%" PRIu32 " clock=%s time=%02d:%02d focus=%d "
               "remaining=%d sessions=%d heap_kib=%d psram_kib=%u internal_notes=%d panel=0x%02x optional_probes=0x%x stack_free=%u touch_actions=%lu "
               "source=%s battery=%s battery_pct=%d charge=%s pmu1=%d pmu2=%d gauge=%d pmu_modules=%d battery_detector=%d usb_host=%d "
               "power_key=%d power_clicks=%lu volume=%d app_order=%u%u%u%u%u%u board=%s notes=%s\n",
               esp_app_get_description()->project_name, esp_app_get_description()->version, v->uptime_seconds,
#ifdef CONFIG_DAYLIGHT_EMODOT
               emodot_backlight_duty(), v->power.battery_mv, emodot_last_detached_mv(), panel_stats,
#endif
               first_paint_ms,
               v->clock_valid ? "set" : "unset", v->hour, v->minute, (int)v->focus_state,
               v->focus_seconds, v->session_count, v->heap_kb,
               (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)/1024),
               memos_internal_ready(), board_panel_id(), (unsigned)peripherals,
               (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned long)touch_actions,
               power_source_name(v->power.source), battery_presence_name(v->power.present), v->power.battery_pct,
               charge_state_name(v->power.charge), v->power.pmu_status1, v->power.pmu_status2, v->power.gauge_raw,
               v->power.modules_raw, v->power.detector_raw, v->power.usb_host, power_key_ready,
               (unsigned long)power_clicks, v->volume, v->app_order[0], v->app_order[1], v->app_order[2],
               v->app_order[3], v->app_order[4], v->app_order[5],
               #ifdef CONFIG_DAYLIGHT_EMODOT
               "emodot-1.8", v->memo_status);
#else
               board_is_cores3se() ? "cores3-se" : "cores3", v->memo_status);
#endif
        return false;
    }
    if (e.action == ACT_NONE) return false;
    ++touch_actions;
    model_action(&model, e.action, now);
    if (e.action >= ACT_BRIGHT_SET_20 && e.action <= ACT_BRIGHT_SET_100) return true;
    if (e.action >= ACT_ALARM_VOLUME_SILENT && e.action <= ACT_ALARM_VOLUME_100) return true;
    if (e.action >= ACT_MOVE_FIRST && e.action <= ACT_MOVE_LAST) return true;
    switch (e.action) {
    case ACT_VOLUME_DOWN: case ACT_VOLUME_UP: memos_set_volume(model.view.volume); return true;
    case ACT_REBOOT: case ACT_POWER_OFF: request_power(e.action == ACT_REBOOT); break;
    case ACT_ALARM_DISMISS: stop_daily_alarm(); break;
    case ACT_ALARM_TOGGLE:
        if (!model.view.alarm_enabled) stop_daily_alarm();
        return true;
    case ACT_MEMO_REFRESH: memos_rescan(); break;
    case ACT_MEMO_RECORD: memos_record(); break;
    case ACT_MEMO_PLAY: memos_play(); break;
    case ACT_MEMO_STOP: memos_stop(); break;
    case ACT_MEMO_PREV: memos_select(-1); break;
    case ACT_MEMO_NEXT: memos_select(1); break;
    case ACT_MEMO_LATEST: memos_latest(); break;
    case ACT_MEMO_DELETE: memos_delete_selected(); break;
    case ACT_MEMO_STORAGE: memos_toggle_storage(); break;
    case ACT_SLEEP_UNTIL_ALARM: sleep_until_alarm(now); break;
    case ACT_DESK_STANDBY_TOGGLE:
        if (model.view.desk_standby && !crashlog_safe_start()) io_wake_init(wake_for_io);
        else io_wake_stop();
        return true;
    case ACT_CLOCK_EDIT: model.view.clock_save_error = false; break;
    case ACT_CLOCK_SAVE:
        model.view.clock_save_error = !board_set_clock(model.view.edit_hour, model.view.edit_minute);
        update_clock(now, true);
        return !model.view.clock_save_error;
    case ACT_PRESET_5: case ACT_PRESET_25: case ACT_PRESET_50: case ACT_FOCUS_TOGGLE:
    case ACT_FOCUS_RESET: case ACT_RECOMMENDED: case ACT_BRIGHT_DOWN: case ACT_BRIGHT_UP:
    case ACT_DIM_TOGGLE: case ACT_PLUGGED_AWAKE_TOGGLE: case ACT_ALARM_SAVE: return true;
    default: break;
    }
    return false;
}

void app_main(void)
{
    inputs = xQueueCreate(24, sizeof(input_t));
    if (!inputs) { ESP_LOGE("daylight", "Cannot allocate input queue"); return; }
    model_init(&model);
    store_init();
    lang_init();
    /* What ended the last start, and whether this one should be a careful one. */
    crashlog_start();
    ESP_ERROR_CHECK(board_init());
    uint64_t now = millis();
    update_clock(now, true);
    store_load(&model, now, wall_time(now));
    int64_t wake_due;
    bool check_wake = !standby_take_alarm(wall_time(now), &wake_due);
    bool woke_to_alarm = model_check_alarm(&model, wake_due);
    if (woke_to_alarm) {
        store_save(&model, now, wall_time(now));
        settings_flush();
    }
    memos_set_volume(model.view.volume);
    power_key_ready = board_power_key_init();
    model.view.power = board_get_power();
    model.view.heap_kb = (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024);
    standby_init();
    standby_show(SCREEN_LIT, model.view.brightness);
    if (board_display_lock(0)) {
        lv_indev_t *touch = touch_pointer = lv_indev_get_next(NULL);
        if (touch) {
            ui_configure_touch(touch);
            ui_touch_on_wake(wake_display);
            lv_indev_add_event_cb(touch, on_display_press, LV_EVENT_PRESSED, NULL);
        }
        diagnostics_init();
        ui_init(on_touch);
        ui_render(&model.view);
        /* With a PIN set, the device starts locked. */
        ui_lock();
        if (crashlog_safe_start()) toast_show(TOAST_WARN, tr("Safe start: card, Wi-Fi and Home layout are off"));
        else if (update_on_trial()) toast_show(TOAST_NOTE, tr("New firmware: on trial for half a minute"));
        else if (crashlog_restarted_by_fault()) toast_show(TOAST_WARN, tr("Restarted after a fault"));
        lv_refr_now(NULL);
        first_paint_ms = (uint32_t)millis();
        board_display_unlock();
    }
    memos_init();
    if (woke_to_alarm) start_daily_alarm(millis());
    if (model.view.desk_standby && !crashlog_safe_start()) io_wake_init(wake_for_io);
    netupdate_init();
    cat_set_voice(cat_speaks);
    peripherals = board_detect_peripherals();
#if DAYLIGHT_STAGE >= 3
    guest_service_init();
#endif
    events_set_waker(wake_for_events);
    console_start(on_usb);
#if DAYLIGHT_STAGE >= 2
    /* Back onto the Wi-Fi network the device was using, when there was one. */
    if (!crashlog_safe_start()) wf_resume();
#endif
    ESP_LOGI("daylight", "Ready: display and touch initialized, UI active");
    bool pending_key = false;
    uint64_t next_key = 0, next_refresh = 0, display_refused = 0;
    enum { DISPLAY_STUCK_MS = 60000 };
#ifdef CONFIG_DAYLIGHT_EMODOT
    enum { STATS_PERIOD = 1000 }; // Time-separated battery ADC readings.
#else
    enum { STATS_PERIOD = 5000 };
#endif
    uint64_t stats_due = now + STATS_PERIOD;
    for (;;) {
        input_t input;
        bool dirty = false;
        /* Sleep until a touch, a USB command or a service event arrives, or
           until the next thing is due: the power key (asked less often the
           darker the display), a setting waiting to be written, the next pass. */
        now = millis();
        uint64_t due = next_refresh;
        if (power_key_ready && next_key < due) due = next_key;
        if (settings_waiting() && now + 400 < due) due = now + 400;
        uint64_t test = standby_test_until();
        if (test && test < due) due = test;
        if (events_pending() && now + 15 < due) due = now + 15;
        uint32_t wait = due > now ? (uint32_t)(due - now) : 0;
        bool have_input = xQueueReceive(inputs, &input, wait ? pdMS_TO_TICKS(wait < 10 ? 10 : wait) : 0) == pdTRUE;
        now = millis();
        if (have_input && input.wake) {
            atomic_store(&wake_queued, false);
            have_input = false;
        }
        if (io_wake_service() && touch_pointer && board_display_lock(10)) {
            lv_indev_read(touch_pointer);
            board_display_unlock();
        }
        settings_service();
        if (events_pending() && board_display_lock(150)) {
            events_deliver();
            board_display_unlock();
        }
        if (power_key_ready && now >= next_key) {
            if (board_take_power_click()) { pending_key = true; ++power_clicks; }
            screen_state_t lit = standby_screen();
            next_key = now + (lit == SCREEN_OFF ? 500 : lit == SCREEN_DIM ? 300 : 180);
            standby_count_pass(true);
        }
        bool tested = test && now >= test;
        if (!have_input && !pending_key && !tested && !atomic_exchange(&brighten, false) && now < next_refresh) continue;
        standby_count_pass(false);
        update_clock(now, false);
        // Account for an expiration before applying any simultaneous input.
        bool finished = model_tick(&model, now);
        if (have_input) dirty = apply(input, now);
        wake_due = -1;
        if (check_wake) check_wake = !standby_take_alarm(wall_time(now), &wake_due);
        bool alarm = model_check_alarm(&model, wake_due) || model_check_alarm(&model, wall_time(now));
        if (dirty || finished || alarm) store_save(&model, now, wall_time(now));
        if (alarm) start_daily_alarm(now);
        else if (finished) memos_chime();
        if (model.view.alarm_ringing && alarm_timeout_ms && now >= alarm_timeout_ms) {
            model_action(&model, ACT_ALARM_DISMISS, now);
            stop_daily_alarm();
        }
        model.view.uptime_seconds = (uint32_t)(now / 1000);
        crashlog_beat(model.view.uptime_seconds, ui_showing_app());
        /* New firmware that has run this long is kept. */
        bool confirmed = update_beat(model.view.uptime_seconds);
        if (now >= stats_due) {
            model.view.heap_kb = (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)/1024);
            model.view.power = board_get_power();
#if DAYLIGHT_STAGE >= 4
            dl_ble_set_battery(model.view.power.present == BATTERY_PRESENT ? model.view.power.battery_pct : -1);
#endif
            if (!power_key_ready) power_key_ready = board_power_key_init();
            stats_due = now + STATS_PERIOD;
        }
        memos_status(&model.view);
        bool audio = model.view.memo_state != MEMO_IDLE, timing = model.view.focus_state == FOCUS_RUNNING;
        if (board_display_lock(50)) {
            if (finished || alarm || pending_key || tested) lv_display_trigger_activity(NULL);
            if (confirmed) toast_show(TOAST_NOTE, tr("New firmware confirmed"));
            /* From a dark display the key only brings the light back. */
            if (pending_key && standby_screen() != SCREEN_OFF) ui_system_button();
            pending_key = false;
            uint32_t inactive = lv_display_get_inactive_time(NULL);
            bool forced = standby_test_until() != 0;
            /* Plugged in, with the owner's leave, the display stays lit. */
            bool plugged = model.view.power.source == POWER_USB || model.view.power.source == POWER_EXTERNAL;
            bool dims = standby_dims(model.view.auto_dim, model.view.plugged_awake, plugged);
            screen_state_t want = forced ? SCREEN_OFF :
                standby_want(dims, inactive, model.view.alarm_ringing, !model.view.desk_standby && (audio || timing));
            /* An app waiting out of sight is let go when the light goes out. */
            if (want == SCREEN_OFF) {
#if DAYLIGHT_STAGE >= 4
                voice_shortcut_interrupt();
#endif
                ui_release_kept();
                /* With a PIN set, a display that went dark comes back locked. */
                ui_lock();
            }
#ifdef CONFIG_DAYLIGHT_EMODOT
            if (want != SCREEN_LIT) arcade_pause();
#endif
            cat_rest(want == SCREEN_LIT ? 0 : want == SCREEN_DIM ? 1 : 2);
            ui_render(&model.view);
#if DAYLIGHT_STAGE >= 4
            uint64_t countdown_due = programs_next_countdown();
#endif
            board_display_unlock();
            standby_show(want, model.view.brightness);
            bool desk_power = model.view.desk_standby && model.view.power.source == POWER_EXTERNAL;
            bool sleep_power = ((model.view.power.source == POWER_BATTERY || desk_power) &&
                                !usb_serial_jtag_is_connected()) || (forced && standby_test_sleeps());
            bool quiet = !audio && radio_idle() && !files_app_busy() && !worker_backlog() && !netupdate_busy();
            standby_allow_sleep(want == SCREEN_OFF && quiet && sleep_power);
            uint32_t finish = timing && model.deadline_ms > now ? (uint32_t)(model.deadline_ms - now) : 0;
            uint32_t wait_ms = standby_refresh_ms(want, audio, model.view.alarm_ringing, timing,
                                                  model.view.clock_valid ? model.view.second : -1, finish);
            next_refresh = now + wait_ms;
            if (stats_due < next_refresh) next_refresh = stats_due;
#if DAYLIGHT_STAGE >= 4
            if (countdown_due && countdown_due < next_refresh) next_refresh = countdown_due;
#endif
            display_refused = 0;
        } else {
            /* The display was busy: come back soon, the light may be waiting. */
            next_refresh = now + 100;
            /* Busy for a whole minute, and no check is running: the UI thread
               is stuck. The restart is recorded like any other fault. */
            if (console_busy() || !display_refused) display_refused = now;
            else if (now - display_refused > DISPLAY_STUCK_MS) esp_system_abort("Display stuck for a minute");
        }
    }
}
