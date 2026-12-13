#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { FOCUS_IDLE, FOCUS_RUNNING, FOCUS_PAUSED, FOCUS_DONE } focus_state_t;
typedef enum { MEMO_IDLE, MEMO_RECORDING, MEMO_PLAYING } memo_state_t;
typedef enum { ALARM_EVERY_DAY, ALARM_WEEKDAYS, ALARM_WEEKENDS, ALARM_REPEATS } alarm_repeat_t;
enum { ALARM_VOLUME_DEFAULT = 80, ALARM_VOLUME_LEVELS = 5 };
extern const uint8_t model_alarm_volumes[ALARM_VOLUME_LEVELS];
typedef enum { BATTERY_UNKNOWN, BATTERY_ABSENT, BATTERY_PRESENT } battery_presence_t;
typedef enum { POWER_UNKNOWN, POWER_USB, POWER_EXTERNAL, POWER_BATTERY } power_source_t;
typedef enum { CHARGE_UNKNOWN, CHARGE_IDLE, CHARGE_CHARGING, CHARGE_FULL, CHARGE_DISCHARGING } charge_state_t;

typedef struct {
    battery_presence_t present;
    power_source_t source;
    charge_state_t charge;
    int battery_pct;
    int pmu_status1, pmu_status2, gauge_raw, modules_raw, detector_raw; // -1 for unavailable registers
    bool usb_host; // Recent USB host frames, independent of PMIC input
    int battery_mv; // Estimated terminal voltage in mV, zero if unavailable.
} power_state_t;

power_state_t power_decode(int status1, int status2, int gauge, int modules, int detector, bool usb_host);
const char *power_source_name(power_source_t source);
const char *battery_presence_name(battery_presence_t present);
const char *charge_state_name(charge_state_t charge);
typedef enum {
    ACT_NONE, ACT_PRESET_5, ACT_PRESET_25, ACT_PRESET_50, ACT_FOCUS_TOGGLE,
    ACT_FOCUS_RESET, ACT_RECOMMENDED, ACT_MEMO_RECORD, ACT_MEMO_PLAY, ACT_MEMO_STOP,
    ACT_CLOCK_EDIT, ACT_HOUR_DOWN, ACT_HOUR_UP, ACT_MIN_DOWN, ACT_MIN_UP,
    ACT_CLOCK_SAVE, ACT_BRIGHT_DOWN, ACT_BRIGHT_UP, ACT_DIM_TOGGLE, ACT_PLUGGED_AWAKE_TOGGLE, ACT_MEMO_REFRESH,
    ACT_ALARM_EDIT, ACT_ALARM_SAVE, ACT_ALARM_TOGGLE, ACT_ALARM_DISMISS,
    ACT_MEMO_PREV, ACT_MEMO_NEXT, ACT_MEMO_DELETE,
    ACT_VOLUME_DOWN, ACT_VOLUME_UP, ACT_REBOOT, ACT_POWER_OFF,
    ACT_MEMO_LATEST, ACT_BRIGHT_SET_20, ACT_BRIGHT_SET_100 = ACT_BRIGHT_SET_20 + 4,
    ACT_ALARM_REPEAT, ACT_DESK_STANDBY_TOGGLE, ACT_SLEEP_UNTIL_ALARM,
    ACT_MEMO_STORAGE,
    ACT_ALARM_VOLUME_SILENT, ACT_ALARM_VOLUME_25, ACT_ALARM_VOLUME_50, ACT_ALARM_VOLUME_80, ACT_ALARM_VOLUME_100,
    ACT_REPEAT_DAILY, ACT_REPEAT_WEEKDAYS, ACT_REPEAT_WEEKENDS,
    ACT_MOVE_FIRST = 1000, ACT_MOVE_LAST = ACT_MOVE_FIRST + 35,
    ACT_EDIT_TIME_FIRST = 2000, ACT_EDIT_TIME_LAST = ACT_EDIT_TIME_FIRST + 1439
} action_t;

typedef struct {
    int hour, minute, second;
    int32_t day; /* local days since 1 January 1970, for the date */
    bool clock_valid, clock_save_error;
    int edit_hour, edit_minute;
    focus_state_t focus_state;
    int focus_seconds, focus_preset, session_count, recommended_minutes;
    const char *recommendation;
    memo_state_t memo_state;
    bool has_memo;
    bool memo_on_sd, memo_sd_ready, memo_clipping;
    uint8_t memo_level;
    int memo_index, memo_count;
    char memo_status[64], memo_detail[96];
    int brightness, heap_kb, volume;
    char system_error[48];
    uint8_t app_order[6];
    power_state_t power;
    bool auto_dim;
    bool plugged_awake; /* with auto_dim: the display stays lit while power comes in from outside */
    bool desk_standby;
    int alarm_hour, alarm_minute;
    alarm_repeat_t alarm_repeat, edit_repeat;
    bool alarm_enabled, alarm_ringing;
    uint8_t alarm_volume;
    uint32_t uptime_seconds;
} view_t;

typedef struct {
    view_t view;
    uint64_t deadline_ms;
    uint64_t remaining_ms;
    uint8_t habits[4][3];
    int32_t last_alarm_day;
} model_t;

void model_init(model_t *m);
bool model_valid_order(const uint8_t order[6]);
action_t model_order_action(const uint8_t before[6], const uint8_t after[6]);
void model_action(model_t *m, action_t action, uint64_t now_ms);
bool model_tick(model_t *m, uint64_t now_ms);  // true once on focus completion
bool model_check_alarm(model_t *m, int64_t local_epoch_seconds);
/* The next occurrence strictly after now, in the same local epoch as the RTC. */
int64_t model_next_alarm(int64_t now, int hour, int minute, alarm_repeat_t repeat);
/* Calendar date as days since 1 January 2000, or -1 outside 2000–2099 or if invalid. */
int model_calendar_days(int year, int month, int day);
