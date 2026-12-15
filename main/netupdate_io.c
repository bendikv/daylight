/* What netupdate needs from the device: one HTTP request at a time, the
   firmware copy that is not running, a task to work in. */
#include "netupdate.h"

#ifdef ESP_PLATFORM
#include "os_stage.h"
#include "update.h"
#include "wifi_service.h"
#if DAYLIGHT_STAGE >= 2
#include "tls_clock.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_pm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    char *location;
    size_t capacity;
} reply_t;

static esp_err_t heard(esp_http_client_event_t *event)
{
    reply_t *reply = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Location"))
        snprintf(reply->location, reply->capacity, "%s", event->header_value);
    return ESP_OK;
}

static int get(const char *url, const char *token, size_t most, nu_sink_t sink, void *context, char *location,
               size_t location_capacity, char *why, size_t capacity)
{
    enum { BLOCK = 4096 };
#if DAYLIGHT_STAGE >= 2
    if (!strncmp(url, "https://", 8) && !tls_clock_wait()) {
        snprintf(why, capacity, "Sync the clock before using HTTPS");
        return 0;
    }
#endif
    reply_t reply = {location, location_capacity};
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 12000,
        .disable_auto_redirect = true, /* netupdate decides where it goes, and with what */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = BLOCK,
        .buffer_size_tx = 2048,
        .event_handler = heard,
        .user_data = &reply,
        .user_agent = "daylight-update",
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    uint8_t *block = malloc(BLOCK);
    char *bearer = token ? malloc(NU_TOKEN_MOST + 8) : NULL;
    int status = 0;
    size_t got = 0;
    if (!client || !block || (token && !bearer)) {
        snprintf(why, capacity, "No memory for the request");
        goto done;
    }
    esp_http_client_set_header(client, "Accept", "application/octet-stream");
    if (token) {
        snprintf(bearer, NU_TOKEN_MOST + 8, "Bearer %s", token);
        esp_http_client_set_header(client, "Authorization", bearer);
    }
    if (esp_http_client_open(client, 0) != ESP_OK || esp_http_client_fetch_headers(client) < 0) {
        snprintf(why, capacity, "No verified connection to the source");
        goto done;
    }
    status = esp_http_client_get_status_code(client);
    while (status == 200) {
        int count = esp_http_client_read(client, (char *)block, BLOCK);
        if (count < 0 || (!count && !esp_http_client_is_complete_data_received(client))) {
            snprintf(why, capacity, "The connection broke");
            status = 0;
        } else if (!count) break;
        else if ((got += (size_t)count) > most) {
            snprintf(why, capacity, "The source sent more than a release holds");
            status = 0;
        } else if (!sink(context, block, (size_t)count)) status = 0; /* the sink knows why */
    }
done:
    if (bearer) memset(bearer, 0, NU_TOKEN_MOST + 8);
    free(bearer);
    free(block);
    if (client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    return status;
}

static esp_pm_lock_handle_t awake;

static void work(void *job)
{
    /* The processor does not nap between packets while this runs. */
    if (!awake) esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "update", &awake);
    if (awake) esp_pm_lock_acquire(awake);
    ((void (*)(void))job)();
    if (awake) esp_pm_lock_release(awake);
    vTaskDelete(NULL);
}

static void spawn(void (*job)(void))
{
    /* The stack is in internal memory: the task writes the flash. */
    if (xTaskCreate(work, "day_update", 10240, (void *)job, 3, NULL) != pdPASS) {
        /* A periodic check must never run networking on the UI thread. */
        netupdate_task_unavailable();
    }
}

static bool online(void)
{
    wf_state_t state;
    int8_t rssi;
    wf_glance(&state, &rssi);
    return state == WF_READY;
}

const nu_port_t *netupdate_device_port(void)
{
    static const nu_port_t port = {get, update_begin, update_write, update_finish, update_abort, spawn, online};
    return &port;
}
#endif
