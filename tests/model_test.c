#include "model.h"
#include "standby.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void countdown(void)
{
    model_t m;
    model_init(&m);
    assert(m.view.focus_state == FOCUS_IDLE && m.view.focus_seconds == 1500);
    model_action(&m, ACT_PRESET_5, 0);
    uint64_t start = (uint64_t)UINT32_MAX - 50;
    model_action(&m, ACT_FOCUS_TOGGLE, start);
    assert(!model_tick(&m, start + 20000));
    assert(m.view.focus_seconds == 280);
    model_action(&m, ACT_FOCUS_TOGGLE, start + 20123);
    assert(m.view.focus_state == FOCUS_PAUSED);
    assert(m.remaining_ms == 279877 && m.view.focus_seconds == 280);
    model_action(&m, ACT_PRESET_50, start + 20124);
    assert(m.view.focus_preset == 5);
    uint64_t resumed = start + 500000;
    assert(!model_tick(&m, resumed));
    model_action(&m, ACT_FOCUS_TOGGLE, resumed);
    assert(!model_tick(&m, resumed + 279876) && m.view.focus_seconds == 1);
    // A late pause cannot prevent the scheduler from emitting the finish event.
    model_action(&m, ACT_FOCUS_TOGGLE, resumed + 279877);
    assert(model_tick(&m, resumed + 279877));
    assert(!model_tick(&m, resumed + 288000));
    assert(m.view.focus_state == FOCUS_DONE && m.view.focus_seconds == 0);
    assert(m.view.session_count == 1);
    model_action(&m, ACT_FOCUS_TOGGLE, resumed + 300000);
    assert(m.view.focus_state == FOCUS_RUNNING && m.view.focus_seconds == 300);
    model_action(&m, ACT_RECOMMENDED, resumed + 300001);
    assert(m.view.focus_preset == 5);
    model_action(&m, ACT_FOCUS_RESET, resumed + 300002);
    assert(m.view.focus_state == FOCUS_IDLE && m.remaining_ms == 300000);
    assert(!model_tick(&m, resumed + 700000));
}

static void recommendation_and_overdue_completion(void)
{
    model_t m;
    model_init(&m);
    assert(m.view.recommended_minutes == 25);
    m.view.clock_valid = true;
    m.view.hour = 22;
    model_action(&m, ACT_RECOMMENDED, 2000);
    assert(m.view.focus_state == FOCUS_RUNNING && m.view.focus_preset == 5);
    assert(model_tick(&m, UINT32_MAX));
    m.view.hour = 9;
    assert(!model_tick(&m, UINT32_MAX));
    assert(m.view.recommended_minutes == 50);
    m.view.session_count = 4;
    model_action(&m, ACT_RECOMMENDED, UINT32_MAX);
    assert(m.view.focus_preset == 5);
    m.view.session_count = INT_MAX;
    assert(model_tick(&m, m.deadline_ms));
    assert(m.view.session_count == INT_MAX);
}

static void clock_and_preferences(void)
{
    model_t m;
    model_init(&m);
    model_action(&m, ACT_CLOCK_EDIT, 0);
    assert(m.view.edit_hour == 12 && m.view.edit_minute == 0);
    m.view.clock_valid = true;
    m.view.hour = 23;
    m.view.minute = 59;
    model_action(&m, ACT_CLOCK_EDIT, 0);
    model_action(&m, ACT_HOUR_UP, 0);
    model_action(&m, ACT_MIN_UP, 0);
    assert(m.view.edit_hour == 0 && m.view.edit_minute == 0);
    model_action(&m, ACT_MIN_DOWN, 0);
    model_action(&m, ACT_HOUR_DOWN, 0);
    assert(m.view.edit_hour == 23 && m.view.edit_minute == 59);
    m.view.hour = 4;
    model_action(&m, ACT_HOUR_UP, 0);
    model_action(&m, ACT_CLOCK_SAVE, 0);
    assert(m.view.hour == 4);
    for (int i = 0; i < 20; ++i) model_action(&m, ACT_BRIGHT_DOWN, 0);
    assert(m.view.brightness == 20);
    for (int i = 0; i < 20; ++i) model_action(&m, ACT_BRIGHT_UP, 0);
    assert(m.view.brightness == 100);
    assert(m.view.volume == 100);
    for (int i = 0; i < 12; ++i) model_action(&m, ACT_VOLUME_DOWN, 0);
    assert(m.view.volume == 0);
    model_action(&m, ACT_VOLUME_UP, 0);
    assert(m.view.volume == 10);
    for (int i = 0; i < 12; ++i) model_action(&m, ACT_VOLUME_UP, 0);
    assert(m.view.volume == 100);
    assert(m.view.auto_dim);
    model_action(&m, ACT_DIM_TOGGLE, 0);
    assert(!m.view.auto_dim);
}

static void daily_alarm_survives_restart(void)
{
    model_t m;
    model_init(&m);
    const int64_t day = 21234 * 86400LL;
    const int64_t at_alarm = day + 7 * 3600 + 12 * 60;
    m.view.edit_hour = 7;
    m.view.edit_minute = 12;
    model_action(&m, ACT_ALARM_SAVE, 0);
    assert(m.view.alarm_enabled);
    assert(!model_check_alarm(&m, at_alarm));
    m.view.clock_valid = true;
    assert(!model_check_alarm(&m, at_alarm - 1));
    assert(model_check_alarm(&m, at_alarm + 3) && m.view.alarm_ringing);
    model_action(&m, ACT_ALARM_DISMISS, 0);
    assert(!m.view.alarm_ringing);
    assert(!model_check_alarm(&m, at_alarm + 20));

    model_t restarted;
    model_init(&restarted);
    restarted.view.clock_valid = true;
    restarted.view.alarm_hour = m.view.alarm_hour;
    restarted.view.alarm_minute = m.view.alarm_minute;
    restarted.view.alarm_enabled = m.view.alarm_enabled;
    restarted.last_alarm_day = m.last_alarm_day; // the persisted day stamp
    assert(!model_check_alarm(&restarted, at_alarm + 45));
    assert(model_check_alarm(&restarted, at_alarm + 86400));
    model_action(&restarted, ACT_ALARM_TOGGLE, 0);
    assert(!restarted.view.alarm_enabled && !restarted.view.alarm_ringing);
    assert(!model_check_alarm(&restarted, at_alarm + 86400 * 2));
}

static void alarms_follow_the_local_week(void)
{
    /* 11 December 2026 was a Friday. Test midnight crossings on both presets. */
    int64_t friday = (10957LL + model_calendar_days(2026, 12, 11)) * 86400;
    int64_t at = friday + 7 * 3600;
    assert(model_next_alarm(at - 1, 7, 0, ALARM_WEEKDAYS) == at);
    assert(model_next_alarm(at, 7, 0, ALARM_WEEKDAYS) == at + 3 * 86400);
    assert(model_next_alarm(at, 7, 0, ALARM_WEEKENDS) == at + 86400);
    assert(model_next_alarm(at + 2 * 86400, 7, 0, ALARM_WEEKENDS) == at + 8 * 86400);
    assert(model_next_alarm(4102444799LL, 0, 0, ALARM_EVERY_DAY) < 0);
    assert(model_next_alarm(at, 24, 0, ALARM_EVERY_DAY) < 0);
    assert(model_next_alarm(at, 7, 0, ALARM_REPEATS) < 0);

    model_t m;
    model_init(&m);
    m.view.clock_valid = true;
    model_action(&m, ACT_ALARM_EDIT, 0);
    model_action(&m, ACT_ALARM_REPEAT, 0);
    assert(m.view.edit_repeat == ALARM_WEEKDAYS && m.view.alarm_repeat == ALARM_EVERY_DAY);
    model_action(&m, ACT_ALARM_SAVE, 0);
    assert(m.view.alarm_repeat == ALARM_WEEKDAYS && m.view.alarm_enabled);
    assert(!model_check_alarm(&m, at + 86400));
    assert(model_check_alarm(&m, at + 3 * 86400));
    model_action(&m, ACT_ALARM_REPEAT, 0);
    assert(m.view.edit_repeat == ALARM_WEEKENDS);
    model_action(&m, ACT_ALARM_EDIT, 0);
    assert(m.view.edit_repeat == ALARM_WEEKDAYS);
}

static void local_habit_learning(void)
{
    model_t m;
    model_init(&m);
    m.view.clock_valid = true;
    m.view.hour = 13;
    uint64_t now = 107;
    for (int i = 0; i < 3; ++i) {
        model_action(&m, ACT_PRESET_50, now);
        model_action(&m, ACT_FOCUS_TOGGLE, now);
        now += 50 * 60 * 1000;
        assert(model_tick(&m, now));
    }
    assert(m.habits[2][2] == 3);
    assert(m.view.recommended_minutes == 50);
    assert(strcmp(m.view.recommendation, "Your usual pace") == 0);
    m.view.hour = 19;
    model_tick(&m, now);
    assert(m.view.recommended_minutes == 25);
    m.view.hour = 13;
    model_action(&m, ACT_RECOMMENDED, now);
    assert(m.view.focus_preset == 50);
    assert(model_tick(&m, m.deadline_ms));
    assert(m.view.recommended_minutes == 5); // scheduled fourth-session break has priority
}

static void power_telemetry(void)
{
    power_state_t s = power_decode(0x28, 0x32, 61, 0x08, 1, true);
    assert(s.source == POWER_USB && s.charge == CHARGE_CHARGING);
    assert(s.present == BATTERY_PRESENT && s.battery_pct == 61);
    s = power_decode(0x28, 0x14, 100, 0x08, 1, false);
    assert(s.source == POWER_EXTERNAL && s.charge == CHARGE_FULL);
    s = power_decode(0x28, 0x15, 100, 0x08, 1, true);
    assert(s.charge == CHARGE_IDLE); // A 100% estimate alone does not prove charge termination.
    s = power_decode(0x08, 0x55, 0, 0x08, 1, false);
    assert(s.source == POWER_BATTERY && s.charge == CHARGE_DISCHARGING && s.battery_pct == 0);
    s = power_decode(0x28, 0x55, 33, 0x08, 1, true);
    assert(s.source == POWER_USB && s.charge == CHARGE_DISCHARGING); // input supplemented by the cell

    s = power_decode(0x20, 0x14, 100, 0x08, 1, true);
    assert(s.present == BATTERY_ABSENT && s.battery_pct == -1 && s.charge == CHARGE_IDLE);
    s = power_decode(0x28, 0x32, 255, 0x08, 1, true);
    assert(s.battery_pct == -1 && s.gauge_raw == 255 && s.charge == CHARGE_CHARGING);
    s = power_decode(0x28, 0x32, 0, 0, 1, true);
    assert(s.battery_pct == -1); // gauge switched off
    s = power_decode(0x20, 0x15, 0, 0x08, 0, false);
    assert(s.present == BATTERY_UNKNOWN && s.charge == CHARGE_UNKNOWN && s.source == POWER_EXTERNAL);
    s = power_decode(0x08, 0x70, 40, 0x08, 1, true);
    assert(s.charge == CHARGE_UNKNOWN && s.source == POWER_UNKNOWN && s.usb_host);
    s = power_decode(-1, -1, -1, -1, -1, true);
    assert(s.source == POWER_UNKNOWN && s.present == BATTERY_UNKNOWN && s.battery_pct == -1);
    assert(s.usb_host && s.pmu_status1 == -1 && s.pmu_status2 == -1);
}

static void reorder_apps(void)
{
    const uint8_t initial[6] = {3, 4, 0, 1, 5, 2};
    const uint8_t invalid[6] = {0, 1, 2, 3, 3, 5};
    assert(!model_valid_order(invalid) && model_order_action(initial, invalid) == ACT_NONE);
    for (int from = 0; from < 6; ++from) {
        for (int to = 0; to < 6; ++to) {
            model_t m;
            model_init(&m);
            memcpy(m.view.app_order, initial, sizeof(initial));
            uint8_t result[6];
            int cursor = 0;
            for (int i = 0; i < 6; ++i) {
                if (i == to) result[i] = initial[from];
                else {
                    if (cursor == from) ++cursor;
                    result[i] = initial[cursor++];
                }
            }
            model_action(&m, model_order_action(initial, result), 0);
            assert(memcmp(m.view.app_order, result, sizeof(result)) == 0);
        }
    }
}

static void display_standby(void)
{
    /* Lit for a minute, dim until five, then off. */
    assert(standby_want(true, 0, false, false) == SCREEN_LIT);
    assert(standby_want(true, 59999, false, false) == SCREEN_LIT);
    assert(standby_want(true, 60000, false, false) == SCREEN_DIM);
    assert(standby_want(true, 299999, false, false) == SCREEN_DIM);
    assert(standby_want(true, 300000, false, false) == SCREEN_OFF);
    /* A running timer or a recording keeps the display at dim. */
    assert(standby_want(true, 3600000, false, true) == SCREEN_DIM);
    /* An alarm lights it; with Auto-dim off it never changes. */
    assert(standby_want(true, 3600000, true, false) == SCREEN_LIT);
    assert(standby_want(false, 3600000, false, false) == SCREEN_LIT);
    /* A lit display is brought up to date every second, audio four times a second. */
    assert(standby_refresh_ms(SCREEN_LIT, false, false, false, 10, 0) == 1000);
    assert(standby_refresh_ms(SCREEN_OFF, true, false, false, 10, 0) == 250);
    assert(standby_refresh_ms(SCREEN_DIM, false, true, false, 10, 0) == 1000);
    /* A dimmed countdown still ticks; in the dark only its end matters. */
    assert(standby_refresh_ms(SCREEN_DIM, false, false, true, 10, 90000) == 1000);
    assert(standby_refresh_ms(SCREEN_OFF, false, false, true, 10, 20000) == 20010);
    /* Otherwise the next pass is when the minute changes. */
    assert(standby_refresh_ms(SCREEN_DIM, false, false, false, 10, 0) == 50030);
    assert(standby_refresh_ms(SCREEN_OFF, false, false, false, 59, 0) == 1030);
    assert(standby_refresh_ms(SCREEN_OFF, false, false, false, -1, 0) == 5000);
    assert(standby_refresh_ms(SCREEN_OFF, false, false, true, 30, 5) == 50);
    const int64_t near_midnight = 1797033540;
    assert(near_midnight % 86400 == 86340);
    assert(standby_recent_alarm(near_midnight, near_midnight + 70));
    assert(!standby_recent_alarm(near_midnight, near_midnight - 1));
    assert(!standby_recent_alarm(near_midnight, near_midnight + 180));
}

static void calendar_dates(void)
{
    assert(model_calendar_days(2000, 1, 1) == 0);
    assert(model_calendar_days(2000, 2, 29) == 59);
    assert(model_calendar_days(2000, 3, 1) == 60);
    assert(model_calendar_days(2001, 1, 1) == 366);
    assert(model_calendar_days(2024, 2, 29) == 8825);
    assert(model_calendar_days(2026, 2, 29) == -1);
    assert(model_calendar_days(2026, 4, 31) == -1);
    assert(model_calendar_days(2026, 13, 1) == -1);
    assert(model_calendar_days(2099, 12, 31) == 36524);
    assert(model_calendar_days(2100, 1, 1) == -1);
}

int main(void)
{
    calendar_dates();
    display_standby();
    countdown();
    recommendation_and_overdue_completion();
    clock_and_preferences();
    daily_alarm_survives_restart();
    alarms_follow_the_local_week();
    local_habit_learning();
    power_telemetry();
    reorder_apps();
    puts("Timer, clock, calendar, preferences, alarms, app reordering, local learning, power decoding and display standby passed.");
    return 0;
}
