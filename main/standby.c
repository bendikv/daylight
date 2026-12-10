#include "standby.h"
#include "board.h"
#include "io_wake.h"
#include "rtc_wake.h"
#include "settings.h"
#include "touch_input.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include <stdatomic.h>
#include <stdio.h>

static screen_state_t screen = SCREEN_LIT;
static int shown_light = -1;
static esp_pm_lock_handle_t awake;
static bool sleeping_allowed;
static atomic_uint_fast32_t sleeps, passes, key_polls, offs;
static atomic_uint_fast64_t slept_us, test_until;
static atomic_bool test_sleeps;
static uint64_t counted_from;
static atomic_int wake_cause;
static atomic_bool wake_recorded, wake_rtc;
static atomic_int_fast64_t wake_offset;

static uint64_t millis(void) { return (uint64_t)esp_timer_get_time() / 1000; }

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
static esp_err_t left_sleep(int64_t slept, void *arg)
{
    (void)arg;
    atomic_fetch_add(&sleeps, 1);
    if (slept > 0) atomic_fetch_add(&slept_us, (uint64_t)slept);
    return ESP_OK;
}
#endif

void standby_init(void)
{
    /* Full speed while a task runs, 40 MHz while idle, and light sleep when
       nothing holds the lock below. The lock is held from the start. */
    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "display", &awake);
    if (awake) esp_pm_lock_acquire(awake);
    const esp_pm_config_t plan = {.max_freq_mhz = 240, .min_freq_mhz = 40, .light_sleep_enable = awake != NULL};
    esp_pm_configure(&plan);
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
    esp_pm_sleep_cbs_register_config_t callbacks = {.exit_cb = left_sleep};
    esp_pm_light_sleep_register_cbs(&callbacks);
#endif
    counted_from = millis();
}

screen_state_t standby_screen(void) { return screen; }

void standby_show(screen_state_t state, int brightness)
{
    int light = state == SCREEN_OFF ? 0 : state == SCREEN_DIM ? 8 : brightness;
    if (state == screen && light == shown_light) return;
    if (state == SCREEN_OFF) {
        board_set_brightness(0);
        board_display_power(false);
        atomic_fetch_add(&offs, 1);
    } else {
        if (screen == SCREEN_OFF) board_display_power(true);
        board_set_brightness(light);
    }
    shown_light = light;
    screen = state;
    /* While not lit, the first touch only brings the light back. */
    ui_touch_set_asleep(state == SCREEN_LIT ? 0 : state == SCREEN_DIM ? 1 : 2);
}

void standby_allow_sleep(bool allow)
{
    if (!awake || allow == sleeping_allowed) return;
    sleeping_allowed = allow;
    if (allow) esp_pm_lock_release(awake);
    else esp_pm_lock_acquire(awake);
}

void standby_count_pass(bool key_poll)
{
    atomic_fetch_add(key_poll ? &key_polls : &passes, 1);
}

bool standby_test(unsigned seconds, bool sleep)
{
    if (seconds < 1 || seconds > 120) return false;
    atomic_store(&sleeps, 0);
    atomic_store(&slept_us, 0);
    atomic_store(&passes, 0);
    atomic_store(&key_polls, 0);
    ui_touch_polls(true);
    counted_from = millis();
    atomic_store(&test_sleeps, sleep);
    atomic_store(&test_until, millis() + (uint64_t)seconds * 1000);
    return true;
}

uint64_t standby_test_until(void)
{
    uint64_t until = atomic_load(&test_until);
    if (until && millis() >= until) {
        atomic_store(&test_until, 0);
        atomic_store(&test_sleeps, false);
        until = 0;
    }
    return until;
}

bool standby_test_sleeps(void) { return atomic_load(&test_sleeps); }

static const char sleep_area[] = "standby", alarm_key[] = "wake_alarm_v1";

static void retire_alarm(void)
{
    if (rtc_wake_disarm(NULL)) settings_erase(sleep_area, alarm_key);
}

void standby_cancel_alarm(void)
{
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    retire_alarm();
}

bool standby_arm_alarm(int64_t when)
{
    int64_t now;
    if (!board_rtc_epoch(&now) || when < now + 3 || when - now > 604800 ||
        !settings_write(sleep_area, alarm_key, &when, sizeof(when))) return false;
    if (!settings_flush()) {
        settings_erase(sleep_area, alarm_key);
        return false;
    }

    /* The on-chip timer still wakes the CPU if the AXP2101 does not act on
       the BM8563 pin. Clear the light-sleep wake sources before deep sleep. */
    if (!rtc_wake_arm(now, when) || !board_rtc_epoch(&now) || when <= now ||
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL) != ESP_OK ||
        esp_sleep_enable_timer_wakeup((uint64_t)(when - now + 1) * 1000000) != ESP_OK) {
        retire_alarm();
        return false;
    }
    return true;
}

bool standby_take_alarm(int64_t now, int64_t *due)
{
    *due = -1;
    int64_t planned;
    if (!settings_read(sleep_area, alarm_key, &planned, sizeof(planned))) return true;
    if (!atomic_load(&wake_recorded)) {
        atomic_store(&wake_cause, esp_sleep_get_wakeup_cause());
        atomic_store(&wake_recorded, true);
    }
    if (now < 946684800LL) return false;
    bool fired = false;
    if (!rtc_wake_disarm(&fired)) return false;
    settings_erase(sleep_area, alarm_key);
    atomic_store(&wake_rtc, fired);
    if (planned >= 946684800LL && planned < 4102444800LL) atomic_store(&wake_offset, now - planned);
    /* Allow a little time for cold boot and I/O, including a slow SD mount. */
    if ((fired || atomic_load(&wake_cause) == ESP_SLEEP_WAKEUP_TIMER) && standby_recent_alarm(planned, now))
        *due = planned;
    return true;
}

void standby_report(char *out, size_t capacity)
{
    static const char *const names[] = {"lit", "dim", "off"};
    snprintf(out, capacity, "screen=%s offs=%lu sleep_allowed=%d over_ms=%llu passes=%lu key_polls=%lu touch_polls=%u sleeps=%lu slept_ms=%llu io_irq=%d io_events=%lu wake_record=%d wake=%d wake_rtc=%d wake_offset_s=%lld",
             names[screen], (unsigned long)atomic_load(&offs), sleeping_allowed, (unsigned long long)(millis() - counted_from),
             (unsigned long)atomic_load(&passes), (unsigned long)atomic_load(&key_polls), ui_touch_polls(false),
             (unsigned long)atomic_load(&sleeps), (unsigned long long)(atomic_load(&slept_us) / 1000),
             io_wake_active(), (unsigned long)io_wake_events(), atomic_load(&wake_recorded),
             atomic_load(&wake_cause), atomic_load(&wake_rtc), (long long)atomic_load(&wake_offset));
}
