#include "model.h"
#include "lang.h"

#include <limits.h>
#include <string.h>

static const int lengths[] = {5, 25, 50};

static void update_recommendation(model_t *m)
{
    view_t *v = &m->view;
    const bool have_clock = v->clock_valid && v->hour >= 0 && v->hour < 24;

    if (v->session_count > 0 && v->session_count % 4 == 0) {
        v->recommendation = N_("Take a breather");
        v->recommended_minutes = 5;
    } else if (have_clock && (v->hour >= 21 || v->hour < 7)) {
        v->recommendation = N_("Wind down");
        v->recommended_minutes = 5;
    } else if (have_clock && v->hour < 12 && v->session_count > 0) {
        v->recommendation = N_("Deep focus");
        v->recommended_minutes = 50;
    } else {
        v->recommendation = have_clock && v->hour < 12 ? N_("Morning focus") : N_("Find your focus");
        v->recommended_minutes = 25;
    }
    if (have_clock && !(v->session_count > 0 && v->session_count % 4 == 0)) {
        const uint8_t *counts = m->habits[v->hour / 6];
        int best = 0;
        for (int i = 1; i < 3; ++i) if (counts[i] > counts[best]) best = i;
        if (counts[best] >= 3 && counts[best] > counts[(best + 1) % 3] &&
            counts[best] > counts[(best + 2) % 3]) {
            v->recommendation = N_("Your usual pace");
            v->recommended_minutes = lengths[best];
        }
    }
}

static void select_preset(model_t *m, int minutes)
{
    m->view.focus_preset = minutes;
    m->view.focus_seconds = minutes * 60;
    m->view.focus_state = FOCUS_IDLE;
    m->remaining_ms = (uint64_t)m->view.focus_seconds * 1000;
    m->deadline_ms = 0;
}

static void update_remaining(model_t *m, uint64_t now_ms)
{
    m->remaining_ms = now_ms < m->deadline_ms ? m->deadline_ms - now_ms : 0;
    m->view.focus_seconds = (int)((m->remaining_ms + 999) / 1000);
}

static void start_countdown(model_t *m, uint64_t now_ms)
{
    m->deadline_ms = now_ms + m->remaining_ms;
    m->view.focus_state = FOCUS_RUNNING;
}

const uint8_t model_alarm_volumes[ALARM_VOLUME_LEVELS] = {0, 25, 50, ALARM_VOLUME_DEFAULT, 100};

void model_init(model_t *m)
{
    memset(m, 0, sizeof(*m));
    for (int i = 0; i < 6; ++i) m->view.app_order[i] = (uint8_t)i;
    m->view.brightness = 70;
    m->view.volume = 100;
    m->view.auto_dim = true;
    m->view.power = power_decode(-1, -1, -1, -1, -1, false);
    m->view.edit_hour = 12;
    m->view.alarm_hour = 7;
    m->view.alarm_volume = ALARM_VOLUME_DEFAULT;
    m->last_alarm_day = -1;
    select_preset(m, 25);
    update_recommendation(m);
}

bool model_tick(model_t *m, uint64_t now_ms)
{
    bool completed = false;
    if (m->view.focus_state == FOCUS_RUNNING) {
        update_remaining(m, now_ms);
        if (!m->remaining_ms) {
            m->view.focus_state = FOCUS_DONE;
            m->deadline_ms = 0;
            if (m->view.session_count < INT_MAX) {
                ++m->view.session_count;
            }
            if (m->view.clock_valid && m->view.hour >= 0 && m->view.hour < 24) {
                uint8_t *counts = m->habits[m->view.hour / 6];
                int slot = m->view.focus_preset == 5 ? 0 : m->view.focus_preset == 50 ? 2 : 1;
                if (counts[slot] >= 15)
                    for (int i = 0; i < 3; ++i) counts[i] /= 2;
                ++counts[slot];
            }
            completed = true;
        }
    }
    update_recommendation(m);
    return completed;
}

bool model_valid_order(const uint8_t order[6])
{
    unsigned seen = 0;
    for (int i = 0; i < 6; ++i) {
        if (order[i] >= 6) return false;
        seen |= 1u << order[i];
    }
    return seen == 0x3f;
}

static void move_entry(uint8_t order[6], int from, int to)
{
    uint8_t app = order[from];
    if (from < to) memmove(order + from, order + from + 1, to - from);
    else if (from > to) memmove(order + to + 1, order + to, from - to);
    order[to] = app;
}

action_t model_order_action(const uint8_t before[6], const uint8_t after[6])
{
    if (!model_valid_order(before) || !model_valid_order(after)) return ACT_NONE;
    int first = 0, last = 5;
    while (first < 6 && before[first] == after[first]) ++first;
    if (first == 6) return ACT_NONE;
    while (last > first && before[last] == after[last]) --last;
    int from = after[last] == before[first] ? first : last;
    int to = from == first ? last : first;
    uint8_t check[6];
    memcpy(check, before, sizeof(check));
    move_entry(check, from, to);
    if (memcmp(check, after, sizeof(check))) return ACT_NONE;
    return (action_t)(ACT_MOVE_FIRST + before[from] * 6 + to);
}

void model_action(model_t *m, action_t action, uint64_t now_ms)
{
    view_t *v = &m->view;
    if (action >= ACT_BRIGHT_SET_20 && action <= ACT_BRIGHT_SET_100) {
        v->brightness = 20 * (1 + action - ACT_BRIGHT_SET_20);
        return;
    }
    if (action >= ACT_ALARM_VOLUME_SILENT && action <= ACT_ALARM_VOLUME_100) {
        v->alarm_volume = model_alarm_volumes[action - ACT_ALARM_VOLUME_SILENT];
        return;
    }
    if (action >= ACT_MOVE_FIRST && action <= ACT_MOVE_LAST) {
        int code = action - ACT_MOVE_FIRST;
        for (int from = 0; from < 6; ++from) {
            if (v->app_order[from] == code / 6) {
                move_entry(v->app_order, from, code % 6);
                break;
            }
        }
        return;
    }
    if (action >= ACT_EDIT_TIME_FIRST && action <= ACT_EDIT_TIME_LAST) {
        unsigned minutes = (unsigned)(action - ACT_EDIT_TIME_FIRST);
        v->edit_hour = minutes / 60;
        v->edit_minute = minutes % 60;
        return;
    }
    const bool can_select = v->focus_state == FOCUS_IDLE || v->focus_state == FOCUS_DONE;

    // If input and expiry coincide, let the regular tick deliver the completion once.
    if (v->focus_state == FOCUS_RUNNING && now_ms >= m->deadline_ms &&
        (action == ACT_FOCUS_TOGGLE || action == ACT_FOCUS_RESET)) {
        return;
    }

    switch (action) {
    case ACT_PRESET_5:
    case ACT_PRESET_25:
    case ACT_PRESET_50:
        if (can_select) {
            int minutes = action == ACT_PRESET_5 ? 5 : (action == ACT_PRESET_25 ? 25 : 50);
            select_preset(m, minutes);
        }
        break;
    case ACT_FOCUS_TOGGLE:
        if (v->focus_state == FOCUS_RUNNING) {
            update_remaining(m, now_ms);
            v->focus_state = FOCUS_PAUSED;
            m->deadline_ms = 0;
        } else {
            if (v->focus_state == FOCUS_DONE) {
                select_preset(m, v->focus_preset);
            }
            start_countdown(m, now_ms);
        }
        break;
    case ACT_FOCUS_RESET:
        select_preset(m, v->focus_preset);
        break;
    case ACT_RECOMMENDED:
        if (can_select) {
            update_recommendation(m);
            select_preset(m, v->recommended_minutes);
            start_countdown(m, now_ms);
        }
        break;
    case ACT_CLOCK_EDIT:
        if (v->clock_valid && v->hour >= 0 && v->hour < 24 &&
            v->minute >= 0 && v->minute < 60) {
            v->edit_hour = v->hour;
            v->edit_minute = v->minute;
        } else {
            v->edit_hour = 12;
            v->edit_minute = 0;
        }
        break;
    case ACT_HOUR_DOWN: v->edit_hour = (v->edit_hour + 23) % 24; break;
    case ACT_ALARM_EDIT:
        v->edit_hour = v->alarm_hour;
        v->edit_minute = v->alarm_minute;
        v->edit_repeat = v->alarm_repeat;
        break;
    case ACT_REPEAT_DAILY: case ACT_REPEAT_WEEKDAYS: case ACT_REPEAT_WEEKENDS:
        v->edit_repeat = action - ACT_REPEAT_DAILY;
        break;
    case ACT_ALARM_REPEAT:
        v->edit_repeat = (v->edit_repeat + 1) % ALARM_REPEATS;
        break;
    case ACT_ALARM_SAVE:
        if (v->alarm_hour != v->edit_hour || v->alarm_minute != v->edit_minute)
            m->last_alarm_day = -1;
        v->alarm_hour = v->edit_hour;
        v->alarm_minute = v->edit_minute;
        v->alarm_repeat = v->edit_repeat;
        v->alarm_enabled = true;
        break;
    case ACT_ALARM_TOGGLE:
        v->alarm_enabled = !v->alarm_enabled;
        if (!v->alarm_enabled) v->alarm_ringing = false;
        break;
    case ACT_ALARM_DISMISS: v->alarm_ringing = false; break;
    case ACT_HOUR_UP:   v->edit_hour = (v->edit_hour + 1) % 24; break;
    case ACT_MIN_DOWN:  v->edit_minute = (v->edit_minute + 59) % 60; break;
    case ACT_MIN_UP:    v->edit_minute = (v->edit_minute + 1) % 60; break;
    case ACT_VOLUME_DOWN:
        v->volume = v->volume > 10 ? v->volume - 10 : 0;
        break;
    case ACT_VOLUME_UP:
        v->volume = v->volume < 90 ? v->volume + 10 : 100;
        break;
    case ACT_BRIGHT_DOWN:
        v->brightness = v->brightness >= 30 ? v->brightness - 10 : 20;
        break;
    case ACT_BRIGHT_UP:
        v->brightness = v->brightness <= 90 ? v->brightness + 10 : 100;
        break;
    case ACT_DIM_TOGGLE:
        v->auto_dim = !v->auto_dim;
        break;
    case ACT_PLUGGED_AWAKE_TOGGLE:
        v->plugged_awake = !v->plugged_awake;
        break;
    case ACT_DESK_STANDBY_TOGGLE:
        v->desk_standby = !v->desk_standby;
        break;
    default:
        // Audio and RTC writes are performed by the board controller.
        break;
    }
}

static bool alarm_matches_day(int64_t day, alarm_repeat_t repeat)
{
    int weekday = ((day % 7) + 4) % 7; /* Unix day zero was a Thursday. */
    bool workday = weekday >= 1 && weekday <= 5;
    return repeat == ALARM_EVERY_DAY ||
           (repeat == ALARM_WEEKDAYS && workday) || (repeat == ALARM_WEEKENDS && !workday);
}

int64_t model_next_alarm(int64_t now, int hour, int minute, alarm_repeat_t repeat)
{
    /* The board stores the local RTC calendar for the years 2000–2099. */
    const int64_t calendar_end = 4102444800LL;
    if (now < 0 || now >= calendar_end || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || (unsigned)repeat >= ALARM_REPEATS) return -1;
    int64_t day = now / 86400;
    int64_t candidate = day * 86400 + hour * 3600 + minute * 60;
    for (unsigned i = 0; i <= 7 && candidate < calendar_end; ++i, ++day, candidate += 86400) {
        if (candidate > now && alarm_matches_day(day, repeat)) return candidate;
    }
    return -1;
}

bool model_check_alarm(model_t *m, int64_t local_epoch_seconds)
{
    view_t *v = &m->view;
    if (!v->alarm_enabled || !v->clock_valid || local_epoch_seconds < 0) return false;
    int32_t day = (int32_t)(local_epoch_seconds / 86400);
    int minute = (int)(local_epoch_seconds % 86400) / 60;
    if (m->last_alarm_day == day || minute != v->alarm_hour * 60 + v->alarm_minute ||
        !alarm_matches_day(day, v->alarm_repeat)) return false;
    m->last_alarm_day = day;
    v->alarm_ringing = true;
    return true;
}

int model_calendar_days(int year, int month, int day)
{
    static const uint16_t before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};
    if (year < 2000 || year > 2099 || month < 1 || month > 12 || day < 1) return -1;
    const int years = year - 2000;
    const bool leap = years % 4 == 0;
    if (day > before[month] - before[month - 1] + (month == 2 && leap)) return -1;
    return years * 365 + (years + 3) / 4 + before[month - 1] + (month > 2 && leap) + day - 1;
}

// X-Powers AXP2101, register map sections 8.2, 0x00/01 (power and charger),
// 0x18 (gauge enable), 0x68 (battery detection) and 0xA4 (percentage).
power_state_t power_decode(int status1, int status2, int gauge, int modules, int detector, bool usb_host)
{
    power_state_t power = {
        .battery_pct = -1, .pmu_status1 = status1, .pmu_status2 = status2,
        .gauge_raw = gauge, .modules_raw = modules, .detector_raw = detector, .usb_host = usb_host,
    };
    if (status1 < 0 || status1 > 0x3f) return power; // The top two bits are reserved zero.
    if (detector >= 0 && (detector & 1)) {
        power.present = (status1 & 0x08) ? BATTERY_PRESENT : BATTERY_ABSENT;
    }
    bool vbus_good = (status1 & 0x20) != 0;
    if (vbus_good) power.source = usb_host ? POWER_USB : POWER_EXTERNAL;
    if (power.present == BATTERY_ABSENT) {
        power.charge = CHARGE_IDLE;
        return power;
    }
    if (power.present != BATTERY_PRESENT) return power;
    if (modules >= 0 && (modules & 0x08) && gauge >= 0 && gauge <= 100) {
        power.battery_pct = gauge;
    }
    if (status2 < 0 || status2 > 0x7f) return power;
    int direction = (status2 >> 5) & 3;
    int phase = status2 & 7;
    if (direction == 2) {
        power.charge = CHARGE_DISCHARGING;
        if (!vbus_good) power.source = POWER_BATTERY;
    } else if (direction == 1) {
        power.charge = CHARGE_CHARGING;
    } else if (direction == 0) {
        if (vbus_good && phase == 4) power.charge = CHARGE_FULL;
        else if (phase < 6) power.charge = CHARGE_IDLE;
    }
    return power;
}

const char *power_source_name(power_source_t source)
{
    switch (source) {
    case POWER_USB: return N_("usb");
    case POWER_EXTERNAL: return N_("external");
    case POWER_BATTERY: return N_("battery");
    default: return N_("unknown");
    }
}

const char *battery_presence_name(battery_presence_t present)
{
    switch (present) {
    case BATTERY_PRESENT: return "present";
    case BATTERY_ABSENT: return "absent";
    default: return N_("unknown");
    }
}

const char *charge_state_name(charge_state_t charge)
{
    switch (charge) {
    case CHARGE_CHARGING: return N_("charging");
    case CHARGE_FULL: return N_("full");
    case CHARGE_DISCHARGING: return N_("discharging");
    case CHARGE_IDLE: return N_("not_charging");
    default: return N_("unknown");
    }
}
