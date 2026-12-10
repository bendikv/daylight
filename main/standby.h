#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the display does when nobody touches the device.

   Lit: as set. Dim: after one minute, the backlight at its lowest. Off: after
   five minutes the panel sleeps and the backlight rail is switched off; the
   picture is kept, so it is there the moment the light returns. A touch, the
   power key, an alarm or a finished timer bring it back.

   With the display off, a slower touch poll backs up the SE interrupt and
   the main loop runs when something is due. The processor can sleep between
   those moments when the current power and activity permit it. */
typedef enum { SCREEN_LIT, SCREEN_DIM, SCREEN_OFF } screen_state_t;

enum { STANDBY_DIM_MS = 60000, STANDBY_OFF_MS = 300000 };

/* dims: the owner's Auto-dim setting. alert: an alarm is ringing. watching:
   something on screen is still worth a glance (a running timer, a recording),
   which keeps the display from going past dim. */
static inline screen_state_t standby_want(bool dims, uint32_t idle_ms, bool alert, bool watching)
{
    if (!dims || alert || idle_ms < STANDBY_DIM_MS) return SCREEN_LIT;
    if (watching || idle_ms < STANDBY_OFF_MS) return SCREEN_DIM;
    return SCREEN_OFF;
}

/* Whether the display dims at all: not with Auto dim off, and not while
   power comes in from outside when the owner chose "Stay awake". */
static inline bool standby_dims(bool auto_dim, bool stay_awake, bool plugged)
{
    return auto_dim && !(stay_awake && plugged);
}

/* How long the main loop may wait before its next pass. second: the clock's
   seconds, or -1 without a clock. finish_ms: until a running timer ends, or 0. */
static inline uint32_t standby_refresh_ms(screen_state_t screen, bool audio, bool alert, bool timer_shown,
                                          int second, uint32_t finish_ms)
{
    if (audio) return 250;
    if (screen == SCREEN_LIT || alert || (timer_shown && screen == SCREEN_DIM)) return 1000;
    /* Nothing on a dimmed or dark display changes before the minute does. */
    uint32_t wait = second < 0 ? 5000 : (uint32_t)(60 - second) * 1000 + 30;
    if (finish_ms && finish_ms + 10 < wait) wait = finish_ms + 10;
    return wait < 50 ? 50 : wait;
}

/* On the device only. */
void standby_init(void);
screen_state_t standby_screen(void);
/* Carries out a change of state. brightness is the owner's setting. */
void standby_show(screen_state_t state, int brightness);
/* Let the processor sleep between tasks while the display is off. */
void standby_allow_sleep(bool allow);
void standby_count_pass(bool key_poll);
/* USB: forces the display off for some seconds, and lets the processor sleep
   even though USB is connected when sleep is set. 0 when no test is running. */
bool standby_test(unsigned seconds, bool sleep);
uint64_t standby_test_until(void);
bool standby_test_sleeps(void);
/* Save and verify the BM8563 alarm and an independent deep-sleep timer. */
bool standby_arm_alarm(int64_t when);
void standby_cancel_alarm(void);
/* At startup, report the due time if a wake fired. An unavailable clock or
   interruption while clearing the RTC should be retried. */
bool standby_take_alarm(int64_t now, int64_t *due);
static inline bool standby_recent_alarm(int64_t planned, int64_t now)
{
    return planned >= 946684800LL && now >= planned && now - planned < 180;
}
void standby_report(char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
