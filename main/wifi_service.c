#include "wifi_service.h"
#include "lang.h"
#include "events.h"
#include "wifi_app.h"
#include "os_stage.h"
#include "radio_coex.h"
#if DAYLIGHT_STAGE >= 4
#include "ble_service.h"
#endif

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char *const names[] = {N_("Radio off"),     N_("Station idle"),      N_("Scanning"),
                                          N_("Joining"),       N_("Waiting for IP"),    N_("LAN ready"),
                                          N_("Retry pending"), N_("Local access point"),
                                          N_("Restart required")};
const char *wf_state_name(wf_state_t state)
{
    return (unsigned)state < sizeof(names) / sizeof(names[0]) ? names[state] : N_("Unknown");
}
const char *wf_auth_name(wf_auth_t type)
{
    static const char *const auth[] = {N_("Open"), N_("WPA2"), N_("WPA3"), N_("Unsupported")};
    return (unsigned)type < 4 ? auth[type] : N_("Unsupported");
}
void wf_wipe(void *buffer, size_t length)
{
    volatile uint8_t *p = buffer;
    while (length--)
        *p++ = 0;
}
void wf_phone_password(char out[9], uint32_t value)
{
    snprintf(out, 9, "%08lu", (unsigned long)(value % 100000000u));
}
static bool ipv4(const char *text, uint32_t *result)
{
    uint32_t address = 0;
    for (int part = 0; part < 4; ++part) {
        if (*text < '0' || *text > '9')
            return false;
        if (*text == '0' && text[1] >= '0' && text[1] <= '9')
            return false;
        unsigned octet = 0, digits = 0;
        do {
            octet = 10 * octet + (unsigned)(*text++ - '0');
            if (++digits > 3 || octet > 255)
                return false;
        } while (*text >= '0' && *text <= '9');
        address = (address << 8) | octet;
        if (part < 3 && *text++ != '.')
            return false;
    }
    *result = address;
    return !*text;
}
static bool unicast(uint32_t ip)
{
    unsigned prefix = ip >> 24;
    return prefix > 0 && prefix != 127 && prefix < 224;
}
bool wf_valid_address(const wf_address_t *a)
{
    uint32_t ip, mask, gateway, dns;
    if (a->dns[0] && (!ipv4(a->dns, &dns) || !unicast(dns)))
        return false;
    if (!a->fixed)
        return true;
    if (!ipv4(a->address, &ip) || !unicast(ip) || !ipv4(a->mask, &mask) ||
        !ipv4(a->gateway, &gateway) || !unicast(gateway) || !mask || !a->dns[0])
        return false;
    uint32_t host = ~mask;
    return host >= 3 && !(host & (host + 1)) && (ip & mask) == (gateway & mask) && ip != gateway &&
           (ip & host) && (ip & host) != host && (gateway & host) && (gateway & host) != host;
}
bool wf_valid_network(const wf_network_t *n, const char *password)
{
    size_t bytes = strnlen(n->ssid, sizeof(n->ssid)), len = strnlen(password, 65);
    if (!bytes || bytes > 32 || (unsigned)n->auth >= WF_UNSUPPORTED)
        return false;
    if (n->auth == WF_OPEN)
        return !len;
    if (len >= 8 && len <= 63)
        return true;
    if (n->auth != WF_WPA2 || len != 64)
        return false;
    for (size_t i = 0; i < len; ++i)
        if (!isxdigit((unsigned char)password[i]))
            return false;
    return true;
}
int wf_choose(const wf_network_t *known, unsigned known_count, int previous,
              const wf_network_t *seen, unsigned seen_count)
{
    enum { UNHEARD = -128, WEAK = -80, CLEARLY = 15 };
    int best = -1, best_rssi = UNHEARD, previous_rssi = UNHEARD;
    for (unsigned k = 0; k < known_count; ++k) {
        int rssi = UNHEARD;
        for (unsigned i = 0; i < seen_count; ++i)
            if (seen[i].auth == known[k].auth && !strcmp(seen[i].ssid, known[k].ssid) && seen[i].rssi > rssi)
                rssi = seen[i].rssi;
        if ((int)k == previous)
            previous_rssi = rssi;
        if (rssi > best_rssi) {
            best = (int)k;
            best_rssi = rssi;
        }
    }
    if (previous_rssi == UNHEARD)
        return best;
    if (previous_rssi < WEAK && best != previous && best_rssi >= previous_rssi + CLEARLY)
        return best;
    return previous;
}
static bool choice_selftest(void)
{
    const wf_network_t known[] = {{.ssid = "home", .auth = WF_WPA2}, {.ssid = "office", .auth = WF_WPA3},
                                  {.ssid = "cafe", .auth = WF_OPEN}};
    wf_network_t seen[] = {{.ssid = "other", .auth = WF_WPA2, .rssi = -30}, {.ssid = "office", .auth = WF_WPA3, .rssi = -60},
                           {.ssid = "home", .auth = WF_WPA2, .rssi = -70}, {.ssid = "cafe", .auth = WF_WPA2, .rssi = -20}};
    /* The previous network is kept while it is usable, even when another is stronger. */
    if (wf_choose(known, 3, 0, seen, 4) != 0 || wf_choose(known, 3, 1, seen, 4) != 1)
        return false;
    /* Out of range, never joined before, or forgotten: the strongest saved network. */
    if (wf_choose(known, 3, 2, seen, 4) != 1 || wf_choose(known, 3, -1, seen, 4) != 1)
        return false;
    /* Barely in range while another is clearly stronger: the stronger one. */
    seen[2].rssi = -86;
    if (wf_choose(known, 3, 0, seen, 4) != 1)
        return false;
    seen[1].rssi = -78;
    if (wf_choose(known, 3, 0, seen, 4) != 0)
        return false;
    /* Nothing known in range, and a name with other security is not the saved network. */
    return wf_choose(known, 3, 0, seen, 1) == -1 && wf_choose(known + 2, 1, 0, seen, 4) == -1 &&
           wf_choose(known, 0, -1, seen, 4) == -1;
}
bool wifi_app_selftest(void)
{
    if (!choice_selftest())
        return false;
    wf_address_t a = {.fixed = true,
                      .address = "192.168.1.24",
                      .mask = "255.255.255.0",
                      .gateway = "192.168.1.1",
                      .dns = "192.168.1.1"};
    wf_network_t n = {.ssid = "local", .auth = WF_WPA2};
    if (!wf_valid_address(&a) || !wf_valid_network(&n, "abcdefgh") || wf_valid_network(&n, "x"))
        return false;
    strcpy(a.mask, "255.0.255.0");
    n.auth = WF_OPEN;
    return !wf_valid_address(&a) && wf_valid_network(&n, "") && !wf_valid_network(&n, "x");
}
#ifdef ESP_PLATFORM
#include "esp_event.h"
#include "settings.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "tls_clock.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum { EV_COMMAND = 1, EV_SCAN = 2, EV_LINK = 4, EV_IP = 8, EV_LOSS = 16, EV_ADDR_LOST = 32 };
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static wf_view_t view, published;
static wf_request_t inbox, current, profiles[WF_PROFILES];
static bool check_lease, servicing, pending, creating_worker, initialized, running, desired,
    waiting_scan, driver_owned, resuming;
/* The saved network the device was on, to return to after a restart. */
static struct { uint8_t wanted, auth; char ssid[33]; } wish;
static TaskHandle_t worker;
static dl_wifi_station_events_t station_events;
static esp_netif_t *sta, *ap;
static esp_event_handler_instance_t wifi_handler, ip_handler;
static unsigned retries;
static int64_t deadline;
static uint8_t profile_count;
static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void message(const char *s)
{
    snprintf(view.notice, sizeof(view.notice), "%s", view.state == WF_FAULT ? N_("Restart to reset Wi-Fi") : s);
}
static void publish(void)
{
    view.profiles = profile_count;
    for (unsigned i = 0; i < WF_PROFILES; ++i)
        view.saved[i] = profiles[i].network;
    if (!memcmp(&published, &view, sizeof(view)))
        return;
    tls_clock_link(view.state == WF_READY);
    ++view.revision;
    portENTER_CRITICAL(&lock);
    published = view;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_WIFI);
}
void wf_read(wf_view_t *out)
{
    portENTER_CRITICAL(&lock);
    *out = published;
    portEXIT_CRITICAL(&lock);
}
void wf_glance(wf_state_t *state, int8_t *rssi)
{
    portENTER_CRITICAL(&lock);
    *state = published.state;
    *rssi = published.connected.rssi;
    portEXIT_CRITICAL(&lock);
}
static uint32_t live_ip(esp_netif_t *iface)
{
    esp_netif_ip_info_t ip = {0};
    return iface && esp_netif_is_netif_up(iface) && esp_netif_get_ip_info(iface, &ip) == ESP_OK ?
               ip.ip.addr : 0;
}

static void station_reset(void)
{
#if DAYLIGHT_STAGE >= 4
    dl_radio_station_lost();
#endif
    portENTER_CRITICAL(&lock);
    dl_wifi_link(&station_events, false);
    portEXIT_CRITICAL(&lock);
}

static void events(void *arg, esp_event_base_t base, int32_t id, void *payload)
{
    esp_netif_t *iface = arg;
    if (!iface) return;
    uint32_t bit = 0;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_SCAN_DONE) {
            bit = EV_SCAN;
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            portENTER_CRITICAL(&lock);
            dl_wifi_link(&station_events, true);
            portEXIT_CRITICAL(&lock);
            bit = EV_LINK;
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            station_reset();
            bit = EV_LOSS;
        }
    } else if (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_STA_LOST_IP) {
        const ip_event_got_ip_t *event = payload;
        if (!event || event->esp_netif != iface) return;
        uint32_t address = live_ip(iface);
        if (id == IP_EVENT_STA_GOT_IP) {
            if (!address || address != event->ip_info.ip.addr) return;
#if DAYLIGHT_STAGE >= 4
            portENTER_CRITICAL(&lock);
            uint32_t prior = station_events.address;
            portEXIT_CRITICAL(&lock);
            if (prior && prior != address) dl_radio_station_lost();
            uint32_t epoch = dl_radio_station_epoch();
#else
            uint32_t epoch = 0;
#endif
            portENTER_CRITICAL(&lock);
            dl_wifi_got_ip(&station_events, address, epoch);
            portEXIT_CRITICAL(&lock);
            bit = EV_IP;
        } else {
            if (address) return; // A delayed loss notice can follow a renewed lease.
#if DAYLIGHT_STAGE >= 4
            dl_radio_station_lost();
#endif
            portENTER_CRITICAL(&lock);
            station_events.address = 0;
            portEXIT_CRITICAL(&lock);
            bit = EV_ADDR_LOST;
        }
    }
    if (bit && worker) xTaskNotify(worker, bit, eSetBits);
}
static void clear_address(void)
{
    view.ip[0] = view.gateway[0] = view.dns[0] = 0;
    memset(&view.connected, 0, sizeof(view.connected));
}
static bool stop_radio(void)
{
    if (view.state == WF_FAULT) return false;
    station_reset();
    desired = waiting_scan = resuming = false;
    deadline = 0;
    bool stopped = !running || esp_wifi_stop() == ESP_OK;
    if (stopped) running = false;
    if (!stopped || (driver_owned && esp_wifi_deinit() != ESP_OK)) {
        view.state = WF_FAULT;
        clear_address();
        wf_wipe(&current, sizeof(current));
        wf_wipe(view.ap_password, sizeof(view.ap_password));
        message(N_("Restart to reset Wi-Fi"));
        return false;
    }
    driver_owned = false;
    if (wifi_handler)
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler);
    if (ip_handler)
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, ip_handler);
    wifi_handler = ip_handler = NULL;
    if (sta)
        esp_netif_destroy_default_wifi(sta);
    if (ap)
        esp_netif_destroy_default_wifi(ap);
    sta = ap = NULL;
    view.state = WF_OFF;
    view.count = 0;
    if (view.probe == 1)
        view.probe = -1;
    clear_address();
    wf_wipe(&current, sizeof(current));
    wf_wipe(view.ap_password, sizeof(view.ap_password));
    view.ap_name[0] = 0;
#if DAYLIGHT_STAGE >= 4
    dl_radio_release(DL_RADIO_WIFI);
#endif
    return true;
}
/* Bluetooth holds the radio while it is on; say so instead of a generic fault. */
static const char *radio_fault(const char *otherwise)
{
#if DAYLIGHT_STAGE >= 4
    if (dl_radio_owner() == DL_RADIO_BLE)
        return N_("Turn Bluetooth off to use Wi-Fi");
#endif
    return otherwise;
}
static esp_err_t start_radio(bool hotspot, bool phone_test)
{
    if (!stop_radio()) return ESP_ERR_INVALID_STATE;
#if DAYLIGHT_STAGE >= 4
    if (!dl_radio_claim(DL_RADIO_WIFI))
        return ESP_ERR_INVALID_STATE;
#endif
    esp_err_t err;
    if (!initialized) {
        err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
            return err;
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
            return err;
        initialized = true;
    }
    esp_log_level_set("wifi", ESP_LOG_NONE);
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0;
    // One active connection. Keep DMA buffers for one receive window and leave
    // internal RAM for the SD/display bus and the HTTP file handler.
    if (init.static_rx_buf_num > 6) init.static_rx_buf_num = 6;
    if (init.rx_ba_win > init.static_rx_buf_num) init.rx_ba_win = init.static_rx_buf_num;
    if (init.dynamic_rx_buf_num > 12) init.dynamic_rx_buf_num = 12;
    if (init.dynamic_tx_buf_num > 12) init.dynamic_tx_buf_num = 12;
    if (init.static_tx_buf_num > 8) init.static_tx_buf_num = 8;
    err = esp_wifi_init(&init);
    if (err != ESP_OK)
        return err;
    driver_owned = true;
    esp_netif_config_t cfg = hotspot ? (esp_netif_config_t)ESP_NETIF_DEFAULT_WIFI_AP()
                                     : (esp_netif_config_t)ESP_NETIF_DEFAULT_WIFI_STA();
    esp_netif_t *iface = esp_netif_new(&cfg);
    if (!iface)
        return ESP_ERR_NO_MEM;
    if (hotspot)
        ap = iface;
    else
        sta = iface;
    err = hotspot ? esp_netif_attach_wifi_ap(iface) : esp_netif_attach_wifi_station(iface);
    if (err == ESP_OK)
        err = hotspot ? esp_wifi_set_default_wifi_ap_handlers()
                      : esp_wifi_set_default_wifi_sta_handlers();
    if (err == ESP_OK)
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK)
        err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, events, hotspot ? NULL : iface,
                                                  &wifi_handler);
    if (err == ESP_OK)
        err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, events, hotspot ? NULL : iface,
                                                  &ip_handler);
    if (err == ESP_OK)
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK)
        return err;
    if (hotspot) {
        // Obtain RF entropy before deriving the AP key. No AP exists during this step.
        err = esp_wifi_start();
        if (err != ESP_OK)
            return err;
        running = true;
        uint8_t random[17];
        esp_fill_random(random, sizeof(random));
        if (phone_test) {
            uint32_t value;
            do {
                value = esp_random();
            } while (value >= 4200000000u);  // Uniform over all eight-digit strings.
            wf_phone_password(view.ap_password, value);
        }
        err = esp_wifi_stop();
        if (err != ESP_OK) {
            wf_wipe(random, sizeof(random));
            return err;
        }
        running = false;
        err = esp_wifi_set_mode(WIFI_MODE_AP);
        if (err != ESP_OK) {
            wf_wipe(random, sizeof(random));
            return err;
        }
        static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
        snprintf(view.ap_name, sizeof(view.ap_name), "Daylight-%02X%02X", random[15], random[16]);
        if (!phone_test) {
            for (int i = 0; i < 16; ++i)
                view.ap_password[i] = alphabet[random[i] & 31];
            view.ap_password[16] = 0;
        }
        wifi_config_t config = {0};
        snprintf((char *)config.ap.ssid, sizeof(config.ap.ssid), "%s", view.ap_name);
        memcpy(config.ap.password, view.ap_password, strlen(view.ap_password));
        config.ap.ssid_len = strlen(view.ap_name);
        config.ap.authmode = WIFI_AUTH_WPA2_PSK;
        config.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
        config.ap.channel = 1;
        config.ap.max_connection = 1;
        err = esp_wifi_set_config(WIFI_IF_AP, &config);
        wf_wipe(&config, sizeof(config));
        wf_wipe(random, sizeof(random));
    }
    if (err == ESP_OK)
        err = esp_wifi_start();
    if (err == ESP_OK) {
        running = true;
        view.state = hotspot ? WF_AP : WF_IDLE;
        if (!hotspot)
            esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        message(hotspot ? N_("Local access only") : N_("2.4 GHz / session profiles"));
    }
    return err;
}
static esp_err_t set_dns(void)
{
    if (!view.settings.dns[0])
        return ESP_OK;
    esp_netif_dns_info_t info = {0};
    info.ip.type = ESP_IPADDR_TYPE_V4;
    esp_err_t err = esp_netif_str_to_ip4(view.settings.dns, &info.ip.u_addr.ip4);
    return err == ESP_OK ? esp_netif_set_dns_info(sta, ESP_NETIF_DNS_MAIN, &info) : err;
}
static esp_err_t configure_address(void)
{
    const wf_address_t *a = &view.settings;
    if (!a->fixed) {
        esp_err_t err = esp_netif_dhcpc_start(sta);
        return err == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED ? ESP_OK : err;
    }
    esp_netif_ip_info_t ip = {0};
    esp_err_t err = esp_netif_dhcpc_stop(sta);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED)
        return err;
    if ((err = esp_netif_str_to_ip4(a->address, &ip.ip)) != ESP_OK ||
        (err = esp_netif_str_to_ip4(a->mask, &ip.netmask)) != ESP_OK ||
        (err = esp_netif_str_to_ip4(a->gateway, &ip.gw)) != ESP_OK)
        return err;
    err = esp_netif_set_ip_info(sta, &ip);
    return err == ESP_OK ? set_dns() : err;
}
static bool actual_address(esp_netif_t *iface)
{
    esp_netif_ip_info_t ip = {0};
    if (!iface || esp_netif_get_ip_info(iface, &ip) != ESP_OK || !ip.ip.addr)
        return false;
    esp_ip4addr_ntoa(&ip.ip, view.ip, sizeof(view.ip));
    esp_ip4addr_ntoa(&ip.gw, view.gateway, sizeof(view.gateway));
    esp_netif_dns_info_t dns = {0};
    if (esp_netif_get_dns_info(iface, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
        dns.ip.type == ESP_IPADDR_TYPE_V4 && dns.ip.u_addr.ip4.addr)
        esp_ip4addr_ntoa(&dns.ip.u_addr.ip4, view.dns, sizeof(view.dns));
    return true;
}
static wf_auth_t auth_type(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:
        return WF_OPEN;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
        return WF_WPA2;
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return WF_WPA3;
    default:
        return WF_UNSUPPORTED;
    }
}
static bool begin_join(void);
static int profile_of(const char *ssid, unsigned auth);
static void scan_done(void)
{
    if (view.probe == 1) {
        uint16_t found = 0;
        bool ok = esp_wifi_scan_get_ap_num(&found) == ESP_OK;
        esp_wifi_clear_ap_list();
        view.probe_count = found > 255 ? 255 : (uint8_t)found;
        view.probe = ok ? 2 : -1;
        stop_radio();
        message(ok ? N_("Radio check complete") : N_("Radio check failed"));
        return;
    }
    static wf_network_t seen[40];
    unsigned heard = 0;
    for (unsigned i = 0; i < 60 && heard < 40; ++i) {
        wifi_ap_record_t record;
        if (esp_wifi_scan_get_ap_record(&record) != ESP_OK)
            break;
        if (!record.ssid[0])
            continue;
        wf_network_t n = {
            .auth = auth_type(record.authmode), .rssi = record.rssi, .channel = record.primary};
        memcpy(n.ssid, record.ssid, 32);
        bool exists = false;
        for (unsigned j = 0; j < heard; ++j)
            if (seen[j].auth == n.auth && !strcmp(seen[j].ssid, n.ssid))
                exists = true;
        if (!exists)
            seen[heard++] = n;
    }
    esp_wifi_clear_ap_list();
    view.count = heard < WF_ROWS ? (uint8_t)heard : WF_ROWS;
    memcpy(view.rows, seen, view.count * sizeof(seen[0]));
    waiting_scan = false;
    deadline = 0;
    view.state = WF_IDLE;
    if (!resuming) {
        message(view.count ? N_("Select a network") : N_("No named networks found"));
        return;
    }
    /* Back to the network used last, or the strongest other saved one. A saved
       network that hides its name cannot be heard, so the last one is tried
       anyway before giving up. */
    wf_network_t known[WF_PROFILES];
    for (unsigned i = 0; i < profile_count; ++i)
        known[i] = profiles[i].network;
    int previous = profile_of(wish.ssid, wish.auth);
    int pick = wf_choose(known, profile_count, previous, seen, heard);
    if (pick < 0)
        pick = previous;
    if (pick < 0) {
        stop_radio();
        message(N_("Saved networks are not in range"));
        return;
    }
    current = profiles[pick];
    current.remember = false;
    retries = 0;
    if (begin_join())
        resuming = true;
}
static void idle_station(const char *reason)
{
    station_reset();
    desired = resuming = false;
    deadline = 0;
    if (waiting_scan) {
        esp_wifi_scan_stop();
        esp_wifi_clear_ap_list();
    }
    waiting_scan = false;
    esp_wifi_disconnect();
    wifi_config_t empty = {0};
    esp_wifi_set_config(WIFI_IF_STA, &empty);
    wf_wipe(&current, sizeof(current));
    clear_address();
    view.state = WF_IDLE;
    message(reason);
}
static bool begin_join(void)
{
    station_reset();
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, current.network.ssid, strlen(current.network.ssid));
    memcpy(cfg.sta.password, current.password, strlen(current.password));
    cfg.sta.threshold.authmode = current.network.auth == WF_OPEN   ? WIFI_AUTH_OPEN
                                 : current.network.auth == WF_WPA3 ? WIFI_AUTH_WPA3_PSK
                                                                   : WIFI_AUTH_WPA2_PSK;
    cfg.sta.pmf_cfg.required = current.network.auth == WF_WPA3;
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    wf_wipe(&cfg, sizeof(cfg));
    if (err == ESP_OK)
        err = configure_address();
    if (err == ESP_OK)
        err = esp_wifi_connect();
    if (err != ESP_OK) {
        idle_station(N_("Join failed / check settings"));
        return false;
    }
    desired = true;
    view.state = WF_JOINING;
    deadline = now_ms() + 18000;
    clear_address();
    message(N_("Associating"));
    return true;
}
/* Saved networks live in the device's settings memory (NVS), as on other
   ESP32 devices. It is not encrypted on this board: someone holding the device
   can read a saved key over USB. "Join once" keeps nothing. */
static bool commit_profiles(void)
{
    /* Written at once: a key does not wait in memory. */
    bool queued = profile_count ? settings_write("day_wifi", "profiles_v1", profiles, profile_count * sizeof(profiles[0]))
                                : settings_erase("day_wifi", "profiles_v1");
    return queued && settings_flush();
}
static int profile_of(const char *ssid, unsigned auth)
{
    for (unsigned i = 0; i < profile_count; ++i)
        if (profiles[i].network.auth == (wf_auth_t)auth && !strcmp(profiles[i].network.ssid, ssid))
            return (int)i;
    return -1;
}
/* Remembers, or forgets, that the device should return to the current network. */
static void set_wish(bool wanted)
{
    typeof(wish) next = {0};
    if (wanted) {
        next.wanted = 1;
        next.auth = (uint8_t)current.network.auth;
        snprintf(next.ssid, sizeof(next.ssid), "%s", current.network.ssid);
    }
    view.rejoin = wanted;
    if (!memcmp(&next, &wish, sizeof(wish)))
        return;
    wish = next;
    settings_write("day_wifi", "rejoin_v1", &wish, sizeof(wish));
}
static void load_profiles(void)
{
    static bool loaded;
    if (loaded)
        return;
    loaded = true;
    size_t n = settings_load("day_wifi", "profiles_v1", profiles, sizeof(profiles));
    if (!settings_read("day_wifi", "rejoin_v1", &wish, sizeof(wish)) || wish.wanted > 1 ||
        wish.ssid[sizeof(wish.ssid) - 1] || !n)
        memset(&wish, 0, sizeof(wish));
    if (!n) {
        /* Nothing saved; a blob larger than the table reads as nothing too. */
        wf_wipe(profiles, sizeof(profiles));
        return;
    }
    bool valid = n % sizeof(profiles[0]) == 0;
    unsigned count = valid ? (unsigned)(n / sizeof(profiles[0])) : 0;
    for (unsigned i = 0; i < count; ++i)
        valid &= wf_valid_network(&profiles[i].network, profiles[i].password);
    if (valid)
        profile_count = (uint8_t)count;
    else {
        wf_wipe(profiles, sizeof(profiles));
        memset(&wish, 0, sizeof(wish));
        message(N_("Saved networks could not be read"));
    }
    view.rejoin = wish.wanted && profile_of(wish.ssid, wish.auth) >= 0;
}
void wf_load_profiles(void)
{
    wf_request_t r = {.type = WF_LOAD};
    wf_submit(&r);
}
void wf_resume(void)
{
    /* Nothing to go back to: the Wi-Fi task is not even started. */
    typeof(wish) saved;
    if (!settings_read("day_wifi", "rejoin_v1", &saved, sizeof(saved)) || saved.wanted != 1)
        return;
    wf_request_t r = {.type = WF_RESUME};
    wf_submit(&r);
}
static void save_profile(void)
{
    if (!current.remember)
        return;
    current.remember = false;
    unsigned i = 0;
    while (i < profile_count && (profiles[i].network.auth != current.network.auth ||
                                 strcmp(profiles[i].network.ssid, current.network.ssid)))
        ++i;
    if (i == WF_PROFILES) {
        message(N_("LAN ready / profile slots full"));
        return;
    }
    if (i == profile_count)
        ++profile_count;
    wf_wipe(&profiles[i], sizeof(profiles[i]));
    profiles[i] = current;
    if (!commit_profiles())
        message(N_("LAN ready / profile write failed"));
}
static void connection_lost(const char *reason)
{
    station_reset();
    if (!desired)
        return;
    clear_address();
    if ((view.retry || resuming) && retries < (resuming ? 2u : 3u)) {
        esp_wifi_disconnect();
        view.state = WF_RETRY;
        deadline = now_ms() + ((int64_t)1000 << retries++);
        message(reason);
    } else if (resuming) {
        /* Nobody asked for the radio just now: leave it off until the next start. */
        stop_radio();
        message(N_("Saved network did not answer"));
    } else
        idle_station(reason);
}
static void handle_request(const wf_request_t *r)
{
    load_profiles();
    if (view.state == WF_FAULT || r->type == WF_LOAD)
        return;
    if (r->type == WF_RESUME) {
        if (!wish.wanted || !profile_count || view.state != WF_OFF)
            return;
        wifi_scan_config_t scan = {.show_hidden = true};
        if (start_radio(false, false) != ESP_OK || esp_wifi_scan_start(&scan, false) != ESP_OK) {
            stop_radio();
            message(radio_fault(N_("Could not rejoin Wi-Fi")));
            return;
        }
        resuming = waiting_scan = true;
        view.state = WF_SCAN;
        deadline = now_ms() + 15000;
        message(N_("Looking for saved networks"));
        return;
    }
#if DAYLIGHT_STAGE >= 4
    if ((r->type == WF_START_AP || r->type == WF_PHONE_AP) && (dl_radio_owner() & DL_RADIO_BLE)) {
        message(N_("Turn Bluetooth off to use Wi-Fi"));
        return;
    }
#endif
    /* Leaving a network is a decision: disconnecting, or switching the radio
       off or to a hotspot while joined or joining. The device does not go
       back by itself after that. A radio that was merely idle keeps the wish. */
    if (!check_lease && (r->type == WF_DISCONNECT || (desired && (r->type == WF_DISABLE || r->type == WF_START_AP))))
        set_wish(false);
    if (r->type == WF_PROBE) {
        if (view.state != WF_OFF) {
            message(N_("Radio check requires Off"));
            return;
        }
        wifi_scan_config_t probe = {.scan_type = WIFI_SCAN_TYPE_PASSIVE};
        if (start_radio(false, false) != ESP_OK || esp_wifi_scan_start(&probe, false) != ESP_OK) {
            stop_radio();
            view.probe = -1;
            message(radio_fault(N_("Radio check failed")));
            return;
        }
        view.probe = 1;
        view.probe_count = 0;
        view.state = WF_SCAN;
        waiting_scan = true;
        deadline = now_ms() + 15000;
        message(N_("Passive radio check"));
        return;
    }
    if (r->type == WF_ENABLE || r->type == WF_START_AP || r->type == WF_PHONE_AP) {
        bool hotspot = r->type != WF_ENABLE;
        if (view.state != WF_OFF && (!hotspot || view.state != WF_IDLE)) {
            message(N_("Disconnect or switch radio off first"));
            return;
        }
        if (start_radio(hotspot, r->type == WF_PHONE_AP) != ESP_OK) {
            stop_radio();
            message(radio_fault(N_("Radio initialization failed")));
        } else if (hotspot)
            actual_address(ap);
        return;
    }
    if (r->type == WF_DISABLE) {
        stop_radio();
        message(N_("Radio off"));
        return;
    }
    if (r->type == WF_FORGET && r->index < profile_count) {
        unsigned i = r->index;
        if (wish.wanted && profile_of(wish.ssid, wish.auth) == (int)i)
            set_wish(false);
        if (desired && profiles[i].network.auth == current.network.auth &&
            !strcmp(profiles[i].network.ssid, current.network.ssid))
            idle_station(N_("Disconnected"));
        wf_request_t removed = profiles[i];
        memmove(&profiles[i], &profiles[i + 1], (profile_count - i - 1) * sizeof(profiles[0]));
        wf_wipe(&profiles[--profile_count], sizeof(profiles[0]));
        if (commit_profiles())
            message(N_("Profile removed"));
        else {
            memmove(&profiles[i + 1], &profiles[i], (profile_count - i) * sizeof(profiles[0]));
            profiles[i] = removed;
            ++profile_count;
            message(N_("Persistent erase failed / retry"));
        }
        wf_wipe(&removed, sizeof(removed));
        return;
    }
    if (r->type == WF_RECONNECT) {
        view.retry = !view.retry;
        if (!view.retry && view.state == WF_RETRY)
            idle_station(N_("Retry canceled"));
        return;
    }
    if (r->type == WF_ADDRESS) {
        if (view.state != WF_OFF && view.state != WF_IDLE) {
            message(N_("Disconnect before changing IP"));
            return;
        }
        if (!wf_valid_address(&r->ip)) {
            message(N_("Invalid address configuration"));
            return;
        }
        view.settings = r->ip;
        message(N_("Address settings applied"));
        return;
    }
    if ((r->type == WF_NEARBY || r->type == WF_USE_PROFILE || r->type == WF_CONNECT) && view.state == WF_OFF) {
        if (start_radio(false, false) != ESP_OK) {
            stop_radio();
            message(radio_fault(N_("Could not enable Wi-Fi. Try again.")));
            return;
        }
    }
    if (!running || !sta) {
        message(N_("Enable station radio first"));
        return;
    }
    if (r->type == WF_DISCONNECT) {
        idle_station(N_("Disconnected"));
        return;
    }
    if (view.state != WF_IDLE) {
        message(N_("Finish current operation first"));
        return;
    }
    if (r->type == WF_NEARBY) {
        wifi_scan_config_t scan = {.show_hidden = true};
        if (esp_wifi_scan_start(&scan, false) != ESP_OK) {
            message(N_("Scan unavailable"));
            return;
        }
        waiting_scan = true;
        view.state = WF_SCAN;
        deadline = now_ms() + 15000;
        message(N_("Scanning 2.4 GHz"));
    } else if (r->type == WF_CONNECT || r->type == WF_USE_PROFILE) {
        if (r->type == WF_USE_PROFILE && r->index >= profile_count) {
            message(N_("Profile unavailable"));
            return;
        }
        const wf_request_t *profile = r->type == WF_CONNECT ? r : &profiles[r->index];
        if (!wf_valid_network(&profile->network, profile->password)) {
            message(N_("Check name, security and key"));
            return;
        }
        current = *profile;
        retries = 0;
        begin_join();
    }
}
static void service_events(uint32_t bits)
{
    if (!running || !sta)
        return;
    if (bits & EV_SCAN) {
        if (waiting_scan)
            scan_done();
        else
            esp_wifi_clear_ap_list();
    }
    bool timed_out = deadline && now_ms() >= deadline;
    if (waiting_scan && timed_out) {
        if (view.probe == 1) {
            stop_radio();
            message(N_("Radio check timed out"));
        } else if (resuming) {
            stop_radio();
            message(N_("Saved networks are not in range"));
        } else
            idle_station(N_("Scan timed out"));
        return;
    }
    if (!desired)
        return;
    if (view.state == WF_RETRY) {
        if (timed_out)
            begin_join();
        return;
    }
    portENTER_CRITICAL(&lock);
    dl_wifi_station_events_t station = station_events;
    portEXIT_CRITICAL(&lock);
#if DAYLIGHT_STAGE >= 4
    uint32_t epoch = dl_radio_station_epoch();
#else
    uint32_t epoch = 0;
#endif
    wifi_ap_record_t associated = {0};
    bool linked = esp_wifi_sta_get_ap_info(&associated) == ESP_OK &&
                  !strncmp((const char *)associated.ssid, current.network.ssid, 32);
    if (linked && view.state == WF_JOINING) {
        view.state = WF_DHCP;
        deadline = now_ms() + 22000;
        timed_out = false;
        message(N_("Waiting for an address"));
    }
    if (linked && (view.state == WF_DHCP || (bits & EV_IP))) {
        if (dl_wifi_ip_matches(station, live_ip(sta), epoch) && set_dns() == ESP_OK && actual_address(sta)) {
#if DAYLIGHT_STAGE >= 4
            if (!dl_radio_station_joined(epoch)) {
                clear_address();
                return;
            }
#endif
            view.state = WF_READY;
            deadline = 0;
            retries = 0;
            view.connected = current.network;
            view.connected.channel = associated.primary;
            view.connected.rssi = associated.rssi;
            message(N_("LAN ready / Internet unchecked"));
            save_profile();
            resuming = false;
            set_wish(profile_of(current.network.ssid, current.network.auth) >= 0);
            return;
        }
    }
    if (view.state == WF_READY && linked && (bits & (EV_IP | EV_ADDR_LOST | EV_LOSS)) &&
        !dl_wifi_ip_matches(station, live_ip(sta), epoch)) {
        view.state = WF_DHCP;
        clear_address();
        deadline = now_ms() + 22000;
        message(N_("Address lost / waiting"));
    }
    if (!linked && (bits & EV_LOSS))
        connection_lost(N_("Link unavailable"));
    else if (timed_out)
        connection_lost(view.state == WF_DHCP ? N_("Address timed out") : N_("Join timed out"));
}
static void service_task(void *unused)
{
    (void)unused;
    for (;;) {
        uint32_t bits = 0;
        TickType_t wait = deadline ? pdMS_TO_TICKS(500) : portMAX_DELAY;
        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        if (bits & EV_COMMAND) {
            wf_request_t request;
            portENTER_CRITICAL(&lock);
            request = inbox;
            wf_wipe(&inbox, sizeof(inbox));
            pending = false;
            servicing = true;
            portEXIT_CRITICAL(&lock);
            handle_request(&request);
            if (request.type == WF_DISABLE || request.type == WF_ENABLE ||
                request.type == WF_START_AP || request.type == WF_PHONE_AP || request.type == WF_CONNECT ||
                request.type == WF_USE_PROFILE || request.type == WF_RESUME)
                bits = 0;
            wf_wipe(&request, sizeof(request));
        }
        service_events(bits);
        publish();
        portENTER_CRITICAL(&lock);
        servicing = false;
        portEXIT_CRITICAL(&lock);
    }
}
static bool submit(const wf_request_t *request, bool checking)
{
    portENTER_CRITICAL(&lock);
    bool create = !worker;
    if (creating_worker || check_lease != checking) {
        portEXIT_CRITICAL(&lock);
        return false;
    }
    if (create)
        creating_worker = true;
    portEXIT_CRITICAL(&lock);
    if (create) {
        TaskHandle_t task = NULL;
        BaseType_t result = xTaskCreate(service_task, "day_wifi", 5120, NULL, 4, &task);
        portENTER_CRITICAL(&lock);
        worker = task;
        creating_worker = false;
        portEXIT_CRITICAL(&lock);
        if (result != pdPASS)
            return false;
    }
    portENTER_CRITICAL(&lock);
    if (check_lease != checking) {
        portEXIT_CRITICAL(&lock);
        return false;
    }
    if (pending && request->type != WF_DISABLE) {
        portEXIT_CRITICAL(&lock);
        return false;
    }
    // A deliberate stop also cancels an enable/AP job still waiting in the mailbox.
    if (pending)
        wf_wipe(&inbox, sizeof(inbox));
    inbox = *request;
    pending = true;
    portEXIT_CRITICAL(&lock);
    xTaskNotify(worker, EV_COMMAND, eSetBits);
    return true;
}
bool wf_submit(const wf_request_t *request)
{
    return request->type != WF_PHONE_AP && submit(request, false);
}
bool wf_check_claim(void)
{
    portENTER_CRITICAL(&lock);
    bool free =
        !check_lease && !pending && !servicing && !creating_worker && published.state == WF_OFF;
    if (free)
        check_lease = true;
    portEXIT_CRITICAL(&lock);
    return free;
}
#ifdef CONFIG_DAYLIGHT_EMODOT
// A game may borrow a joined station, or start an empty one in RAM. Keep
// station credentials, reconnect policy and any ongoing association untouched.
bool wf_game_claim(bool *started)
{
    portENTER_CRITICAL(&lock);
    wf_state_t state=published.state;
    bool ok=!check_lease && !pending && !servicing && !creating_worker &&
            (state==WF_OFF || state==WF_IDLE || state==WF_READY);
    if(ok)check_lease=true;
    portEXIT_CRITICAL(&lock);
    if(!ok)return false;
    *started=state==WF_OFF;
    if (*started && !submit(&(wf_request_t){.type=WF_ENABLE},true)) {
        wf_check_release();
        return false;
    }
    return true;
}

void wf_game_release(bool started)
{
    if(started) submit(&(wf_request_t){.type=WF_DISABLE},true);
    wf_check_release();
}
#endif

bool wf_check_radio(bool enable)
{
    wf_request_t request = {.type = enable ? WF_START_AP : WF_DISABLE};
    return submit(&request, true);
}
bool wf_check_phone_ap(void)
{
    wf_request_t request = {.type = WF_PHONE_AP};
    return submit(&request, true);
}
void wf_check_release(void)
{
    portENTER_CRITICAL(&lock);
    check_lease = false;
    portEXIT_CRITICAL(&lock);
}
#else
bool wf_check_claim(void)
{
    return false;
}
bool wf_check_radio(bool on)
{
    (void)on;
    return false;
}
bool wf_check_phone_ap(void) { return false; }
void wf_check_release(void) {}
static wf_view_t sim;
void wf_simulate_view(const wf_view_t *view)
{
#if DAYLIGHT_STAGE >= 4
    if (sim.state == WF_READY && (view->state != WF_READY ||
        strcmp(sim.connected.ssid, view->connected.ssid) || strcmp(sim.ip, view->ip)))
        dl_radio_station_lost();
#endif
    uint32_t next = sim.revision + 1;
    sim = *view;
    sim.revision = next;
    events_post(EVENT_WIFI);
}
void wf_load_profiles(void) {}
void wf_resume(void) {}
void wf_read(wf_view_t *out)
{
    *out = sim;
}
void wf_glance(wf_state_t *state, int8_t *rssi)
{
    *state = sim.state;
    *rssi = sim.connected.rssi;
}
bool wf_submit(const wf_request_t *r)
{
    (void)r;
    snprintf(sim.notice, sizeof(sim.notice), "%s", N_("Radio needs the CoreS3"));
    ++sim.revision;
    events_post(EVENT_WIFI);
    return true;
}
#endif
bool wifi_app_probe_start(void)
{
    wf_request_t r = {.type = WF_PROBE};
    return wf_submit(&r);
}
void wifi_app_status(char *out, size_t capacity)
{
    wf_view_t v;
    wf_read(&v);
    snprintf(out, capacity,
             "state=%s profiles=%u rejoin=%d nearby=%u auto_retry=%d ipv4=%s probe=%d probe_count=%u",
             wf_state_name(v.state), (unsigned)v.profiles, v.rejoin, (unsigned)v.count, v.retry,
             v.ip[0] ? "yes" : "no", v.probe, (unsigned)v.probe_count);
    wf_wipe(&v, sizeof(v));
}
