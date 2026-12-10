#include "tls_clock.h"
#include "model.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

typedef enum { NO_TIME, SNTP_TIME, USB_TIME, COMPARED_TIME } source_t;
typedef struct {
    int64_t epoch;
    int64_t monotonic;
    source_t source;
} clock_sample_t;

static portMUX_TYPE clock_lock = portMUX_INITIALIZER_UNLOCKED;
static clock_sample_t sample;
static atomic_bool linked;
static bool running; /* SNTP lifecycle is owned by the Wi-Fi worker. */

static bool plausible(int64_t epoch)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const char date[] = __DATE__;
    int month = 1;
    while (month <= 12 && strncmp(months + (month - 1) * 3, date, 3)) ++month;
    int day = atoi(date + 4), year = atoi(date + 7);
    int since_2000 = model_calendar_days(year, month, day);
    /* Allow a build machine on either side of the date line. This floor also
       rejects an unset system clock or an NTP reply from the wrong era. */
    int64_t floor = since_2000 >= 0 ? 946684800LL + (int64_t)(since_2000 - 2) * 86400 : 1735689600LL;
    return epoch >= floor && epoch < 4102444800LL; /* Before 2100. */
}

static void remember(int64_t epoch, source_t source)
{
    clock_sample_t next = {epoch, esp_timer_get_time(), source};
    portENTER_CRITICAL(&clock_lock);
    sample = next;
    portEXIT_CRITICAL(&clock_lock);
}

static void synchronized(struct timeval *tv)
{
    /* ESP-IDF applies the SNTP sample to the system clock before notification.
       An implausible reply never makes the TLS clock ready. */
    if (plausible(tv->tv_sec)) remember(tv->tv_sec, SNTP_TIME);
}

void tls_clock_link(bool station_ready)
{
    atomic_store(&linked, station_ready);
    if (station_ready && !running) {
#if CONFIG_LWIP_SNTP_MAX_SERVERS >= 3
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
            3, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.cloudflare.com", "time.google.com"));
#else
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#endif
        cfg.wait_for_sync = false; /* Waiters observe our accepted sample instead. */
        cfg.sync_cb = synchronized;
        running = esp_netif_sntp_init(&cfg) == ESP_OK;
    } else if (!station_ready && running) {
        esp_netif_sntp_deinit();
        running = false;
    }
}

static bool now(clock_sample_t *reference, int64_t *utc, int64_t *age)
{
    portENTER_CRITICAL(&clock_lock);
    *reference = sample;
    portEXIT_CRITICAL(&clock_lock);
    int64_t elapsed = esp_timer_get_time() - reference->monotonic;
    *utc = time(NULL);
    *age = elapsed / 1000000;
    /* The clock normally refreshes hourly. Bound the age of a holdover and
       reject a wall clock that no longer matches the accepted time sample. */
    return reference->source != NO_TIME && elapsed >= 0 && *age < 48 * 3600 &&
           llabs(*utc - (reference->epoch + *age)) <= 5;
}

bool tls_clock_ready(void)
{
    clock_sample_t reference;
    int64_t utc, age;
    return now(&reference, &utc, &age);
}

bool tls_clock_wait(void)
{
    int64_t deadline = esp_timer_get_time() + 12000000;
    while (!tls_clock_ready()) {
        if (!atomic_load(&linked) || esp_timer_get_time() >= deadline) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return true;
}

static bool install(int64_t epoch, source_t source)
{
    if (!plausible(epoch)) return false;
    struct timeval utc = {.tv_sec = (time_t)epoch, .tv_usec = 0};
    if (settimeofday(&utc, NULL) != 0) return false;
    remember(epoch, source);
    return true;
}

bool tls_clock_set_utc(int64_t epoch) { return install(epoch, USB_TIME); }
bool tls_clock_set_compared_utc(int64_t epoch) { return install(epoch, COMPARED_TIME); }

void tls_clock_report(char *out, size_t capacity)
{
    static const char *const names[] = {"none", "sntp", "usb", "clock-app"};
    clock_sample_t reference;
    int64_t utc, age;
    if (now(&reference, &utc, &age))
        snprintf(out, capacity, "state=synced source=%s utc=%" PRId64 " age_s=%" PRId64,
                 names[reference.source], utc, age);
    else
        snprintf(out, capacity, "state=waiting source=none utc=0 age_s=0");
}
