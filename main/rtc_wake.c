#include "rtc_wake.h"
#include <string.h>
#include <time.h>

enum {
    CONTROL_2 = 0x01, ALARMS = 0x09,
    TIMER_IE = 1u << 0, ALARM_IE = 1u << 1, TIMER_FLAG = 1u << 2,
    ALARM_FLAG = 1u << 3, TIMER_PULSE = 1u << 4,
};
static i2c_master_dev_handle_t rtc;

void rtc_wake_bind(i2c_master_dev_handle_t clock) { rtc = clock; }

static bool read(uint8_t reg, uint8_t *data, size_t count)
{
    return rtc && i2c_master_transmit_receive(rtc, &reg, 1, data, count, 60) == ESP_OK;
}

/* A write of one preserves a flag, even if it arrived after our read. */
static bool interrupt_control(uint8_t before, bool enabled)
{
    uint8_t control = (before & (TIMER_IE | TIMER_PULSE)) | TIMER_FLAG |
                      (enabled ? ALARM_IE : 0);
    uint8_t data[] = {CONTROL_2, control}, after;
    return i2c_master_transmit(rtc, data, sizeof(data), 60) == ESP_OK &&
           read(CONTROL_2, &after, 1) &&
           (after & (TIMER_IE | TIMER_PULSE | ALARM_IE | ALARM_FLAG)) ==
           (control & (TIMER_IE | TIMER_PULSE | ALARM_IE));
}

bool rtc_wake_disarm(bool *fired)
{
    uint8_t status;
    if (!read(CONTROL_2, &status, 1) || !interrupt_control(status, false)) return false;
    if (fired) *fired = (status & (ALARM_IE | ALARM_FLAG)) == (ALARM_IE | ALARM_FLAG);
    return true;
}

static uint8_t bcd(int value) { return (uint8_t)((value / 10) * 16 + value % 10); }

bool rtc_wake_arm(int64_t now, int64_t when)
{
    /* The chip compares fields without a month/year. Within the next week a
       day of month is enough. The unused weekday register may differ from
       the Gregorian calendar if old firmware set the clock. */
    if (now < 946684800LL || when <= now || when >= 4102444800LL ||
        when - now > 7 * 86400 || when % 60) return false;
    struct tm date;
    time_t epoch = (time_t)when;
    if ((int64_t)epoch != when || !gmtime_r(&epoch, &date)) return false;
    uint8_t status;
    if (!read(CONTROL_2, &status, 1) || (status & TIMER_IE) ||
        !interrupt_control(status, false)) return false;
    uint8_t alarm[] = {ALARMS, bcd(date.tm_min), bcd(date.tm_hour), bcd(date.tm_mday), 0x80};
    uint8_t actual[sizeof(alarm) - 1];
    if (i2c_master_transmit(rtc, alarm, sizeof(alarm), 60) != ESP_OK ||
        !read(ALARMS, actual, sizeof(actual)) || memcmp(actual, alarm + 1, sizeof(actual))) return false;
    if (interrupt_control(status, true)) return true;
    rtc_wake_disarm(NULL);
    return false;
}
