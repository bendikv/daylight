#include "store.h"
#include "settings.h"
#include <string.h>

typedef struct {
    int64_t saved_rtc;
    uint32_t remaining_ms;
    int32_t sessions, last_alarm_day;
    uint8_t state, preset, brightness, auto_dim;
    uint8_t alarm_hour, alarm_minute, alarm_enabled;
    uint8_t habits[4][3];
} record_t;

/* The shell's preferences, in the settings store (settings.h). */
static const char area[] = "daylight", alarm_volume_key[] = "alarm_volume_v1";
static int last_alarm_volume = -1;

void store_init(void) { settings_init(); }

void store_load(model_t *m, uint64_t now_ms, int64_t rtc)
{
    record_t r = {0};
    int32_t volume = settings_int(area, "volume", -1);
    if (volume >= 0 && volume <= 100) m->view.volume = volume;
    int32_t alarm_volume = settings_int(area, alarm_volume_key, -1);
    if (alarm_volume < 0 || alarm_volume > 100) {
        /* Preserve a legacy mute on first upgrade, then keep both settings independent. */
        alarm_volume = volume == 0 ? 0 : ALARM_VOLUME_DEFAULT;
        last_alarm_volume = settings_set_int(area, alarm_volume_key, alarm_volume) ? alarm_volume : -1;
    } else {
        last_alarm_volume = alarm_volume;
    }
    m->view.alarm_volume = (uint8_t)alarm_volume;
    m->view.plugged_awake = settings_int(area, "awake_usb_v1", 0) == 1;
    m->view.desk_standby = settings_int(area, "desk_sleep_v1", 0) == 1;
    int32_t repeat = settings_int(area, "alarm_days_v1", ALARM_EVERY_DAY);
    if (repeat >= 0 && repeat < ALARM_REPEATS) m->view.alarm_repeat = repeat;
    uint8_t order[6];
    if (settings_read(area, "app_order", order, sizeof(order)) && model_valid_order(order))
        memcpy(m->view.app_order, order, sizeof(order));
    if (!settings_read(area, "state_v1", &r, sizeof(r))) return;
    if ((r.preset != 5 && r.preset != 25 && r.preset != 50) || r.state > FOCUS_DONE ||
        r.remaining_ms > (uint32_t)r.preset * 60000 || r.brightness < 20 || r.brightness > 100 ||
        r.sessions < 0 || r.alarm_hour >= 24 || r.alarm_minute >= 60) return;
    view_t *v = &m->view;
    v->focus_preset = r.preset;
    v->focus_state = r.state;
    v->session_count = r.sessions;
    v->brightness = r.brightness;
    v->auto_dim = r.auto_dim != 0;
    v->alarm_hour = r.alarm_hour;
    v->alarm_minute = r.alarm_minute;
    v->alarm_enabled = r.alarm_enabled != 0;
    m->last_alarm_day = r.last_alarm_day;
    memcpy(m->habits, r.habits, sizeof(m->habits));
    m->remaining_ms = r.remaining_ms;
    if (v->focus_state == FOCUS_RUNNING) {
        if (r.saved_rtc > 0 && rtc >= r.saved_rtc) {
            uint64_t elapsed = (uint64_t)(rtc - r.saved_rtc) * 1000;
            m->remaining_ms = elapsed >= r.remaining_ms ? 0 : r.remaining_ms - elapsed;
            m->deadline_ms = now_ms + m->remaining_ms;
        } else {
            v->focus_state = FOCUS_PAUSED;
        }
    }
    v->focus_seconds = (int)((m->remaining_ms + 999) / 1000);
}

bool store_save(const model_t *m, uint64_t now_ms, int64_t rtc)
{
    const view_t *v = &m->view;
    uint32_t left = (uint32_t)m->remaining_ms;
    if (v->focus_state == FOCUS_RUNNING)
        left = m->deadline_ms > now_ms ? (uint32_t)(m->deadline_ms - now_ms) : 0;
    record_t r = {
        .saved_rtc = rtc, .remaining_ms = left, .sessions = v->session_count,
        .last_alarm_day = m->last_alarm_day, .state = v->focus_state,
        .preset = v->focus_preset, .brightness = v->brightness, .auto_dim = v->auto_dim,
        .alarm_hour = v->alarm_hour, .alarm_minute = v->alarm_minute,
        .alarm_enabled = v->alarm_enabled,
    };
    memcpy(r.habits, m->habits, sizeof(r.habits));
    /* Kept in memory and written once the taps have stopped (settings.h). */
    static record_t last;
    static uint8_t last_order[6];
    static int last_volume = -1, last_awake = -1, last_desk = -1, last_repeat = -1;
    bool ok = true;
    if (memcmp(&last, &r, sizeof(r))) {
        ok &= settings_write(area, "state_v1", &r, sizeof(r));
        last = r;
    }
    if (last_awake != v->plugged_awake) {
        ok &= settings_set_int(area, "awake_usb_v1", v->plugged_awake);
        last_awake = v->plugged_awake;
    }
    if (last_desk != v->desk_standby && settings_set_int(area, "desk_sleep_v1", v->desk_standby))
        last_desk = v->desk_standby;
    if (last_repeat != (int)v->alarm_repeat && settings_set_int(area, "alarm_days_v1", v->alarm_repeat))
        last_repeat = v->alarm_repeat;
    ok &= last_desk == v->desk_standby && last_repeat == (int)v->alarm_repeat;
    if (last_volume != v->volume) {
        ok &= settings_set_int(area, "volume", v->volume);
        last_volume = v->volume;
    }
    if (last_alarm_volume != v->alarm_volume) {
        if (settings_set_int(area, alarm_volume_key, v->alarm_volume)) last_alarm_volume = v->alarm_volume;
        else ok = false;
    }
    if (memcmp(last_order, v->app_order, sizeof(last_order))) {
        ok &= settings_write(area, "app_order", v->app_order, sizeof(v->app_order));
        memcpy(last_order, v->app_order, sizeof(last_order));
    }
    return ok;
}
