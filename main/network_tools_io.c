#include "network_tools_io.h"
#include "lang.h"
#include "events.h"
#include "wifi_service.h"
#include "ble_service.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stdlib.h>
bool net_host_valid(const char *s)
{
    size_t n = strnlen(s, 128);
    if (!n || n >= 127)
        return false;
    int label = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (!label || s[i - 1] == '-')
                return false;
            label = 0;
        } else {
            if (!(isalnum(c) || c == '-') || (!label && c == '-') || ++label > 63)
                return false;
        }
    }
    return label && s[n - 1] != '-';
}
static uint32_t u32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
bool net_clock_packet(const uint8_t *p, size_t n, const uint8_t cookie[8], int64_t *unix_us)
{
    if (n < 48 || (p[0] >> 6) == 3 || ((p[0] >> 3) & 7) < 3 || ((p[0] >> 3) & 7) > 4 ||
        (p[0] & 7) != 4 || p[1] == 0 || p[1] > 15 || memcmp(cookie, p + 24, 8))
        return false;
    uint32_t raw = u32be(p + 40);
    if (!raw && !u32be(p + 44))
        return false;
    int64_t utc = (int64_t)raw - 2208988800LL;
    if (utc < 946684800LL)
        utc += 4294967296LL;
    if (utc >= 4102444800LL)
        return false;
    *unix_us = utc * 1000000LL + ((uint64_t)u32be(p + 44) * 1000000 >> 32);
    return true;
}
enum { CLOCK_SAMPLE_MS = 120000 };
/* Keep successful results with the connection that produced them, even across
   a quick reconnect to the same SSID while the app was in its Wi-Fi panel. */
static void filter_results(net_result_t *out, uint32_t now_ms)
{
    if (out->station_epoch != dl_radio_station_epoch()) {
        out->dns[0] = out->https[0] = out->clock[0] = 0;
        out->compared = false;
    } else if (out->compared && now_ms - out->sample_ms >= CLOCK_SAMPLE_MS) {
        out->compared = false;
        out->clock[0] = 0;
    }
}
#ifdef ESP_PLATFORM
#include "board.h"
#include "tls_clock.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include <unistd.h>
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static net_result_t snapshot;
static uint32_t epoch;
static bool in_flight;
static int64_t sample_utc, sampled_at;
static int sample_zone;
typedef struct {
    net_job_t type;
    char host[128];
    int zone;
    uint32_t epoch, station_epoch;
} net_command_t;
static bool current(uint32_t gen)
{
    portENTER_CRITICAL(&lock);
    bool active = gen == epoch;
    portEXIT_CRITICAL(&lock);
    return active;
}
static void emit(net_result_t *out, uint32_t gen)
{
    portENTER_CRITICAL(&lock);
    if (gen == epoch) {
        out->revision = snapshot.revision + 1;
        snapshot = *out;
    }
    portEXIT_CRITICAL(&lock);
}
void net_read(net_result_t *out)
{
    portENTER_CRITICAL(&lock);
    *out = snapshot;
    portEXIT_CRITICAL(&lock);
    filter_results(out, (uint32_t)(esp_timer_get_time() / 1000));
}
static bool resolve(const char *host, const char *service, struct sockaddr_in *out)
{
    struct addrinfo hint = {.ai_family = AF_INET,
                            .ai_socktype = !strcmp(service, "123") ? SOCK_DGRAM : SOCK_STREAM};
    struct addrinfo *response = NULL;
    if (lwip_getaddrinfo(host, service, &hint, &response) || !response)
        return false;
    memcpy(out, response->ai_addr, sizeof(*out));
    lwip_freeaddrinfo(response);
    return true;
}
static void check_https(const net_command_t *cmd, net_result_t *out)
{
    struct sockaddr_in addr;
    if (!resolve(cmd->host, "443", &addr)) {
        strcpy(out->dns, N_("Name lookup failed"));
        return;
    }
    strcpy(out->dns, N_("Name resolved"));
    if (!tls_clock_wait()) {
        strcpy(out->https, N_("Sync the clock before using HTTPS"));
        return;
    }
    if (!current(cmd->epoch))
        return;
    char url[160];
    snprintf(url, sizeof(url), "https://%s/", cmd->host);
    esp_http_client_config_t cfg = {.url = url,
                                    .method = HTTP_METHOD_HEAD,
                                    .timeout_ms = 4500,
                                    .disable_auto_redirect = true,
                                    .crt_bundle_attach = esp_crt_bundle_attach,
                                    .buffer_size = 640,
                                    .buffer_size_tx = 512};
    esp_http_client_handle_t http = esp_http_client_init(&cfg);
    if (!http) {
        strcpy(out->https, N_("HTTP client unavailable"));
        return;
    }
    esp_err_t err = esp_http_client_perform(http);
    int status = esp_http_client_get_status_code(http);
    if (err == ESP_OK && status >= 100)
        snprintf(out->https, sizeof(out->https), tr("TLS verified / HTTP %d"), status);
    else
        strcpy(out->https, N_("No verified HTTPS response"));
    esp_http_client_cleanup(http);
}
static void compare(const net_command_t *cmd, net_result_t *out)
{
    struct sockaddr_in address;
    if (!resolve(cmd->host, "123", &address)) {
        strcpy(out->clock, N_("Time server lookup failed"));
        return;
    }
    if (!current(cmd->epoch))
        return;
    int sock = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        strcpy(out->clock, N_("Socket unavailable"));
        return;
    }
    struct timeval timeout = {.tv_sec = 3};
    lwip_setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    uint8_t request[48] = {0}, reply[128], cookie[8];
    request[0] = 0x23;
    esp_fill_random(cookie, sizeof(cookie));
    memcpy(request + 40, cookie, 8);
    int64_t t1 = esp_timer_get_time();
    int n = -1;
    if (lwip_connect(sock, (struct sockaddr *)&address, sizeof(address)) == 0 &&
        lwip_send(sock, request, 48, 0) == 48)
        n = lwip_recv(sock, reply, sizeof(reply), 0);
    int64_t t4 = esp_timer_get_time(), utc;
    lwip_close(sock);
    if (n < 48 || t4 - t1 > 3000000 || !net_clock_packet(reply, (size_t)n, cookie, &utc)) {
        strcpy(out->clock, N_("Invalid or missing time reply"));
        return;
    }
    // Remove the server's processing time from the observed round trip.
    int64_t server_us =
        ((int64_t)(int32_t)(u32be(reply + 40) - u32be(reply + 32))) * 1000000 +
        (((int64_t)u32be(reply + 44) - (int64_t)u32be(reply + 36)) * 1000000 / 4294967296LL);
    if (server_us < 0 || server_us > t4 - t1) {
        strcpy(out->clock, N_("Unusable server timestamps"));
        return;
    }
    utc += (t4 - t1 - server_us) / 2;
    int64_t rtc;
    if (!board_rtc_epoch(&rtc)) {
        strcpy(out->clock, N_("RTC unreadable"));
        return;
    }
    out->delta = (utc + 500000) / 1000000 + cmd->zone * 60 - rtc;
    out->rtt = (unsigned)((t4 - t1 + 500) / 1000);
    out->compared = true;
    out->sample_ms = (uint32_t)(t4 / 1000);
    portENTER_CRITICAL(&lock);
    if (epoch == cmd->epoch) {
        sample_utc = utc;
        sampled_at = t4;
        sample_zone = cmd->zone;
    }
    portEXIT_CRITICAL(&lock);
    snprintf(out->clock, sizeof(out->clock), tr("Offset %+lld s / RTT %lu ms"), (long long)out->delta,
             (unsigned long)out->rtt);
}
static void execute(void *arg)
{
    net_command_t cmd = *(net_command_t *)arg;
    free(arg);
    net_result_t out;
    net_read(&out);
    out.station_epoch = cmd.station_epoch;
    if (cmd.type == NET_APPLY) {
        int64_t now = esp_timer_get_time(), utc = 0, target = 0;
        portENTER_CRITICAL(&lock);
        if (out.compared && epoch == cmd.epoch && sampled_at && now - sampled_at < CLOCK_SAMPLE_MS * 1000LL &&
            cmd.zone == sample_zone) {
            utc = (sample_utc + (now - sampled_at) + 500000) / 1000000;
            target = utc + sample_zone * 60;
        }
        portEXIT_CRITICAL(&lock);
        int64_t back;
        bool ok = target && current(cmd.epoch) && cmd.station_epoch == dl_radio_station_epoch() &&
                  tls_clock_set_compared_utc(utc) && board_set_rtc_epoch(target) &&
                  board_rtc_epoch(&back) && llabs(back - target) <= 1;
        strcpy(out.clock, ok ? N_("RTC correction verified") : N_("Sample expired or RTC write failed"));
        out.compared = false;
    } else {
        wf_view_t wifi;
        wf_read(&wifi);
        snprintf(out.link, sizeof(out.link), "%s", wf_state_name(wifi.state));
        snprintf(out.ip, sizeof(out.ip), "%s", wifi.ip);
        snprintf(out.gateway, sizeof(out.gateway), "%s", wifi.gateway);
        bool ready = wifi.state == WF_READY;
        wf_wipe(&wifi, sizeof(wifi));
        if (cmd.type == NET_CHECK) {
            strcpy(out.dns, N_("Not checked"));
            strcpy(out.https, N_("Not checked"));
            if (ready)
                check_https(&cmd, &out);
        } else {
            out.compared = false;
            if (ready)
                compare(&cmd, &out);
            else
                strcpy(out.clock, N_("Join a station network first"));
        }
    }
    out.busy = false;
    emit(&out, cmd.epoch);
    portENTER_CRITICAL(&lock);
    in_flight = false;
    snapshot.busy = false;
    ++snapshot.revision;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_NETWORK);
    vTaskDelete(NULL);
}
bool net_run(net_job_t type, const char *host, int zone)
{
    if (!net_host_valid(host) || zone < -720 || zone > 840)
        return false;
    net_command_t *cmd = calloc(1, sizeof(*cmd));
    if (!cmd)
        return false;
    cmd->type = type;
    cmd->station_epoch = dl_radio_station_epoch();
    cmd->zone = zone;
    snprintf(cmd->host, sizeof(cmd->host), "%s", host);
    portENTER_CRITICAL(&lock);
    if (in_flight) {
        portEXIT_CRITICAL(&lock);
        free(cmd);
        return false;
    }
    in_flight = true;
    cmd->epoch = ++epoch;
    snapshot.busy = true;
    ++snapshot.revision;
    if (type == NET_COMPARE) {
        sampled_at = 0;
        snapshot.compared = false;
    }
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_NETWORK);
    if (xTaskCreate(execute, "day_netjob", 6144, cmd, 4, NULL) == pdPASS)
        return true;
    free(cmd);
    portENTER_CRITICAL(&lock);
    in_flight = false;
    snapshot.busy = false;
    ++snapshot.revision;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_NETWORK);
    return false;
}
void net_clear_results(void)
{
    portENTER_CRITICAL(&lock);
    snapshot.dns[0]=snapshot.https[0]=snapshot.clock[0]=0;
    snapshot.compared=false;
    ++snapshot.revision;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_NETWORK);
}
void net_close(void)
{
    portENTER_CRITICAL(&lock);
    ++epoch;
    snapshot.busy = in_flight;
    if (snapshot.compared) snapshot.clock[0] = 0;
    snapshot.compared = false;
    sampled_at = 0;
    ++snapshot.revision;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_NETWORK);
}
#else
#include "lvgl.h"
static net_result_t snapshot;
void net_simulate_result(const net_result_t *result)
{
    uint32_t next = snapshot.revision + 1;
    snapshot = *result;
    snapshot.station_epoch = dl_radio_station_epoch();
    if (snapshot.compared && !snapshot.sample_ms) snapshot.sample_ms = lv_tick_get();
    snapshot.revision = next;
    events_post(EVENT_NETWORK);
}
bool net_run(net_job_t type, const char *host, int zone)
{
    (void)type;
    (void)zone;
    if (!net_host_valid(host))
        return false;
    snprintf(snapshot.link, sizeof(snapshot.link), "%s", N_("Radio off"));
    snprintf(snapshot.clock, sizeof(snapshot.clock), "%s", N_("Join a station network first"));
    strcpy(snapshot.dns, N_("Not checked"));
    strcpy(snapshot.https, N_("Not checked"));
    ++snapshot.revision;
    events_post(EVENT_NETWORK);
    return true;
}
void net_read(net_result_t *out)
{
    *out = snapshot;
    filter_results(out, lv_tick_get());
}
void net_close(void)
{
    if (snapshot.compared) snapshot.clock[0] = 0;
    snapshot.compared = false;
}
void net_clear_results(void)
{
    snapshot.dns[0]=snapshot.https[0]=snapshot.clock[0]=0;
    snapshot.compared=false;
    ++snapshot.revision;
    events_post(EVENT_NETWORK);
}
#endif
