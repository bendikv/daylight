#include "ble_service.h"
#include "lang.h"
#include "pixel_font.h"
#include "events.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

const char *dl_ble_state_name(dl_ble_state_t state)
{
    static const char *const names[] = {N_("Bluetooth off"), N_("Starting"),  N_("Ready"),             N_("Scanning"),
                                        N_("Connecting"),    N_("Connected"), N_("Visible to phones"), N_("Stopping"),
                                        N_("Restart required")};
    return (unsigned)state < sizeof(names) / sizeof(names[0]) ? names[state] : N_("Unknown");
}
void dl_ble_format_addr(dl_ble_addr_t a, char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a.bytes[5], a.bytes[4], a.bytes[3], a.bytes[2],
             a.bytes[1], a.bytes[0]);
}
const char *dl_ble_uuid_name(const char *uuid)
{
    static const struct { uint16_t id; const char *name; } known[] = {
        {0x1800, N_("Generic Access")},      {0x1801, N_("Generic Attribute")},  {0x1802, N_("Immediate Alert")},
        {0x1803, N_("Link Loss")},           {0x1804, N_("Tx Power")},           {0x1805, N_("Current Time")},
        {0x1809, N_("Health Thermometer")},  {0x180A, N_("Device Information")}, {0x180D, N_("Heart Rate")},
        {0x180F, N_("Battery")},             {0x1810, N_("Blood Pressure")},     {0x1812, N_("Keyboard or mouse")},
        {0x1816, N_("Cycling Speed")},       {0x1818, N_("Cycling Power")},      {0x181A, N_("Environment")},
        {0x181C, N_("User Data")},           {0x181D, N_("Weight Scale")},       {0x1826, N_("Fitness Machine")},
        {0x2A00, N_("Device Name")},         {0x2A01, N_("Appearance")},         {0x2A04, N_("Connection Settings")},
        {0x2A05, N_("Service Changed")},     {0x2A06, N_("Alert Level")},        {0x2A07, N_("Tx Power Level")},
        {0x2A19, N_("Battery Level")},       {0x2A1C, N_("Temperature Reading")},{0x2A24, N_("Model Number")},
        {0x2A25, N_("Serial Number")},       {0x2A26, N_("Firmware Version")},   {0x2A27, N_("Hardware Version")},
        {0x2A28, N_("Software Version")},    {0x2A29, N_("Manufacturer")},       {0x2A2B, N_("Current Time")},
        {0x2A37, N_("Heart Rate Reading")},  {0x2A38, N_("Sensor Location")},    {0x2A4D, N_("Input Report")},
        {0x2A50, N_("PnP ID")},              {0x2A6D, N_("Pressure")},           {0x2A6E, N_("Temperature")},
        {0x2A6F, N_("Humidity")},            {0x2AA6, N_("Address Resolution")}, {0x2B29, N_("Client Features")},
        {0x2B2A, N_("Database Hash")},       {0x2B3A, N_("Server Features")},
    };
    static const struct { const char *uuid, *name; } vendor[] = {
        {DAYLIGHT_BLE_SERVICE_UUID, N_("Daylight link")},
        {DAYLIGHT_BLE_ECHO_UUID, N_("Daylight message")},
        {DAYLIGHT_BLE_SECURE_UUID, N_("Daylight paired message")},
        {"6e400001-b5a3-f393-e0a9-e50e24dcca9e", N_("Serial link")},
        {"6e400002-b5a3-f393-e0a9-e50e24dcca9e", N_("Serial link / send")},
        {"6e400003-b5a3-f393-e0a9-e50e24dcca9e", N_("Serial link / receive")},
    };
    if (!uuid) return NULL;
    if (uuid[0] == '0' && (uuid[1] == 'x' || uuid[1] == 'X') && strlen(uuid) == 6) {
        unsigned id = (unsigned)strtoul(uuid + 2, NULL, 16);
        for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
            if (known[i].id == id) return known[i].name;
        return NULL;
    }
    for (size_t i = 0; i < sizeof(vendor) / sizeof(vendor[0]); ++i)
        if (!strcasecmp(vendor[i].uuid, uuid)) return vendor[i].name;
    return NULL;
}
const char *dl_ble_maker_name(uint16_t maker)
{
    static const struct { uint16_t id; const char *name; } makers[] = {
        {0x0006, "Microsoft"}, {0x000D, "Texas Instruments"}, {0x004C, "Apple"},  {0x0059, "Nordic"},
        {0x0075, "Samsung"},   {0x0087, "Garmin"},            {0x009E, "Bose"},   {0x00E0, "Google"},
        {0x012D, "Sony"},      {0x0157, "Huami"},             {0x0171, "Amazon"}, {0x02E5, "Espressif"},
        {0x038F, "Xiaomi"},    {0x0499, "Ruuvi"},
    };
    for (size_t i = 0; i < sizeof(makers) / sizeof(makers[0]); ++i)
        if (makers[i].id == maker) return makers[i].name;
    return NULL;
}
void dl_ble_format_value(const uint8_t *value, size_t length, char *out, size_t capacity)
{
    if (!capacity) return;
    out[0] = 0;
    if (!length) { snprintf(out, capacity, "(empty)"); return; }
    bool text = true;
    for (size_t i = 0; i < length; ++i)
        if (value[i] < 32 || value[i] > 126) text = false;
    if (text) {
        size_t n = length < capacity - 1 ? length : capacity - 1;
        memcpy(out, value, n);
        out[n] = 0;
        return;
    }
    size_t used = 0;
    for (size_t i = 0; i < length; ++i) {
        if (used + 6 >= capacity) { snprintf(out + used, capacity - used, ".."); return; }
        used += (size_t)snprintf(out + used, capacity - used, i ? " %02X" : "%02X", value[i]);
    }
}
int dl_ble_parse_value(const char *text, uint8_t *out, size_t capacity)
{
    if (!text) return -1;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        size_t count = 0;
        int high = -1;
        for (const char *p = text + 2; *p; ++p) {
            if (*p == ' ' || *p == ':' || *p == ',') continue;
            if (!isxdigit((unsigned char)*p)) return -1;
            int digit = isdigit((unsigned char)*p) ? *p - '0' : 10 + (tolower((unsigned char)*p) - 'a');
            if (high < 0) { high = digit; continue; }
            if (count >= capacity) return -1;
            out[count++] = (uint8_t)(high << 4 | digit);
            high = -1;
        }
        return high >= 0 || !count ? -1 : (int)count;
    }
    size_t length = strlen(text);
    if (length > capacity) return -1;
    memcpy(out, text, length);
    return (int)length;
}
void dl_ble_clean_name(const uint8_t *raw, size_t length, char *out, size_t capacity)
{
    size_t used = pixel_font_clean(raw, length, out, capacity);
    while (used && out[used - 1] == ' ') out[--used] = 0;
}
typedef struct {
    uint8_t data[BLE_VALUE_MAX];
    uint8_t length;
} message_t;

typedef struct {
    message_t open, paired;
} messages_t;

static const char greeting[] = "Hello from Daylight";

static void reset_messages(messages_t *messages)
{
    memset(messages, 0, sizeof(*messages));
    memcpy(messages->open.data, greeting, sizeof(greeting) - 1);
    messages->open.length = sizeof(greeting) - 1;
}

static message_t *message_slot(messages_t *messages, bool paired)
{
    return paired ? &messages->paired : &messages->open;
}

static void set_message(message_t *slot, const uint8_t *data, uint8_t length)
{
    memcpy(slot->data, data, length);
    slot->length = length;
}

static bool link_action(dl_ble_action_t action)
{
    return (action >= DL_BT_DISCONNECT && action <= DL_BT_REJECT) || action == DL_BT_SEND;
}

static bool link_matches(const dl_ble_request_t *request, const dl_ble_view_t *current)
{
    if (request->link_id != current->link_id) return false;
    if (request->action == DL_BT_DISCONNECT && current->state == DL_BLE_CONNECTING) return true;
    return current->state == DL_BLE_CONNECTED && (request->action != DL_BT_SEND || current->peripheral);
}

bool ble_selftest(char *message, size_t capacity)
{
    char text[40];
    uint8_t bytes[8];
    dl_ble_addr_t address = {.type = 1, .bytes = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB}};
    dl_ble_format_addr(address, text);
    bool ok = !strcmp(text, "AB:89:67:45:23:01");
    ok = ok && dl_ble_parse_value("0x2A 09", bytes, sizeof(bytes)) == 2 && bytes[0] == 0x2A && bytes[1] == 9;
    ok = ok && dl_ble_parse_value("0x2", bytes, sizeof(bytes)) == -1 && dl_ble_parse_value("hi", bytes, 8) == 2;
    ok = ok && dl_ble_parse_value("0x010203", bytes, 2) == -1;
    dl_ble_format_value((const uint8_t *)"Lamp", 4, text, sizeof(text));
    ok = ok && !strcmp(text, "Lamp");
    dl_ble_format_value((const uint8_t[]){0x57, 0x00}, 2, text, sizeof(text));
    ok = ok && !strcmp(text, "57 00");
    const char *battery = dl_ble_uuid_name("0x180f"), *own = dl_ble_uuid_name(DAYLIGHT_BLE_ECHO_UUID);
    ok = ok && battery && !strcmp(battery, "Battery") && own && !dl_ble_uuid_name("0xfff0");
    ok = ok && dl_ble_maker_name(0x004C) && !dl_ble_maker_name(BLE_NO_MAKER);
    dl_ble_clean_name((const uint8_t *)"Band 9\0\0", 8, text, sizeof(text));
    ok = ok && !strcmp(text, "Band 9");
    dl_ble_clean_name((const uint8_t *)"Ana\xE2\x80\x99s caf\xC3\xA9 ", 14, text, sizeof(text));
    ok = ok && !strcmp(text, "Ana\xE2\x80\x99s caf\xC3\xA9");
    /* Cyrillic is kept, what the fonts cannot draw becomes one mark, and a
       character is never cut in half. */
    dl_ble_clean_name((const uint8_t *)"\xD0\x9C\xD1\x96\xD0\xB9 \xE6\x97\xA5\xF0\x9F\x98\x80\xFF", 15, text, sizeof(text));
    ok = ok && !strcmp(text, "\xD0\x9C\xD1\x96\xD0\xB9 ???");
    dl_ble_clean_name((const uint8_t *)"\xD0\x9C\xD1\x96\xD0\xB9", 6, text, 6);
    ok = ok && !strcmp(text, "\xD0\x9C\xD1\x96");
    dl_ble_clean_name((const uint8_t *)"Long name", 9, text, 5);
    ok = ok && !strcmp(text, "Long");
    messages_t messages;
    reset_messages(&messages);
    const uint8_t open[] = {1, 2, 3}, paired[] = {4, 5};
    message_t *public_slot = message_slot(&messages, false), *paired_slot = message_slot(&messages, true);
    set_message(public_slot, open, sizeof(open));
    set_message(paired_slot, paired, sizeof(paired));
    ok = ok && public_slot->length == sizeof(open) && !memcmp(public_slot->data, open, sizeof(open)) &&
         paired_slot->length == sizeof(paired) && !memcmp(paired_slot->data, paired, sizeof(paired));
    reset_messages(&messages);
    ok = ok && public_slot->length == sizeof(greeting) - 1 &&
         !memcmp(public_slot->data, greeting, sizeof(greeting) - 1) &&
         paired_slot->length == 0 && !memcmp(paired_slot->data, (const uint8_t[BLE_VALUE_MAX]){0}, BLE_VALUE_MAX);
    snprintf(message, capacity, "%s", ok ? "Bluetooth formats and message isolation passed"
                                         : "Bluetooth format or message isolation failed");
    return ok;
}

/* All owner and station transitions use the same lock. */
static dl_radio_policy_t radio;
#ifdef ESP_PLATFORM
static portMUX_TYPE radio_lock = portMUX_INITIALIZER_UNLOCKED;
#define RADIO_ENTER() portENTER_CRITICAL(&radio_lock)
#define RADIO_EXIT() portEXIT_CRITICAL(&radio_lock)
#else
#define RADIO_ENTER() (void)0
#define RADIO_EXIT() (void)0
#endif
bool dl_radio_claim(dl_radio_t owner)
{
    RADIO_ENTER();
    bool granted = dl_radio_policy_claim(&radio, owner);
    RADIO_EXIT();
    return granted;
}
void dl_radio_release(dl_radio_t owner)
{
    RADIO_ENTER();
    dl_radio_policy_release(&radio, owner);
    RADIO_EXIT();
}
dl_radio_t dl_radio_owner(void)
{
    RADIO_ENTER();
    dl_radio_t owner = radio.owners;
    RADIO_EXIT();
    return owner;
}

uint32_t dl_radio_station_epoch(void)
{
    RADIO_ENTER();
    uint32_t epoch = radio.station_epoch;
    RADIO_EXIT();
    return epoch;
}
void dl_radio_station_lost(void)
{
    RADIO_ENTER();
    dl_radio_policy_station_lost(&radio);
    RADIO_EXIT();
}
bool dl_radio_station_joined(uint32_t epoch)
{
    RADIO_ENTER();
    bool ready = dl_radio_policy_station_joined(&radio, epoch);
    RADIO_EXIT();
    return ready;
}
bool dl_radio_paired_available(void)
{
#if !defined(ESP_PLATFORM) || (defined(CONFIG_BT_NIMBLE_ENABLED) && defined(CONFIG_ESP_COEX_SW_COEXIST_ENABLE))
    RADIO_ENTER();
    bool available = dl_radio_policy_available(&radio);
    RADIO_EXIT();
    return available;
#else
    return false;
#endif
}
static bool claim_paired_radio(void)
{
    RADIO_ENTER();
    bool claimed = dl_radio_policy_claim_paired(&radio);
    RADIO_EXIT();
    return claimed;
}
#ifdef ESP_PLATFORM
static bool paired_radio(void)
{
    RADIO_ENTER();
    bool paired = radio.paired;
    RADIO_EXIT();
    return paired;
}
#endif
static bool paired_station_lost(void)
{
    RADIO_ENTER();
    bool lost = radio.station_lost;
    RADIO_EXIT();
    return lost;
}

static bool paired_action_allowed(dl_ble_action_t action)
{
    return action == DL_BT_OFF || action == DL_BT_DISCONNECT || action == DL_BT_CONNECT ||
           action == DL_BT_SERVICES || action == DL_BT_CHARS || action == DL_BT_READ;
}
#if defined(ESP_PLATFORM) && defined(CONFIG_BT_NIMBLE_ENABLED)
#include <limits.h>
#include <stdatomic.h>
#include "board.h"
#include "esp_app_desc.h"
#include "esp_bt.h"
#include "netupdate.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void ble_store_config_init(void);

/* The worker task owns power, scanning and every request from the app. NimBLE
   reports results on its host task. Both update `view` under `guard`; neither
   calls into NimBLE from the worker while holding it. */
enum { EV_WAKE = 1 };
enum { SUBSCRIPTIONS = 8 };
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t guard;
/* The working state and the copy handed to the screen are about 2 KB each.
   They are created with the first request and kept in PSRAM. */
static struct { dl_ble_view_t view, published; messages_t messages; } *shared;
#define view (shared->view)
#define published (shared->published)
static dl_ble_request_t inbox;
static bool pending, creating_worker, host_up, want_adv;
static atomic_bool synced, host_exited, reset_required;
static atomic_int stop_result;
enum { STOP_PENDING = INT_MIN, HOST_STOP_WAIT_MS = 5000 };

static _Atomic(const char *) paired_stop;
static int64_t paired_deadline; /* Worker only: select or authenticate before this time. */
static ble_addr_t expected_peer; /* Guarded by guard. */
static TaskHandle_t worker;
static uint8_t own_type;
static uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t echo_handle, secure_handle, battery_handle;
static uint16_t chr_def[BLE_CHR_MAX], chr_overflow, service_end, subscriptions[SUBSCRIPTIONS];
static struct { uint16_t chr, cccd; uint8_t properties; bool enable; } change;
static volatile int battery_level = -1, battery_sent = -1;

static void hold(void) { xSemaphoreTake(guard, portMAX_DELAY); }
static void release(void) { xSemaphoreGive(guard); }
static void note(const char *text) { snprintf(view.notice, sizeof(view.notice), "%s", text); }
static void publish(void)
{
    if (!memcmp(&published, &view, sizeof(view))) return;
    ++view.revision;
    portENTER_CRITICAL(&lock);
    published = view;
    portEXIT_CRITICAL(&lock);
    events_post(EVENT_BLUETOOTH);
}
static void say(const char *text)
{
    hold();
    note(text);
    publish();
    release();
}
void dl_ble_snapshot(dl_ble_view_t *out)
{
    if (!shared) {
        memset(out, 0, sizeof(*out));
        return;
    }
    portENTER_CRITICAL(&lock);
    *out = published;
    portEXIT_CRITICAL(&lock);
}
dl_ble_state_t dl_ble_glance(void)
{
    if (!shared) return DL_BLE_OFF;
    portENTER_CRITICAL(&lock);
    dl_ble_state_t state = published.state;
    portEXIT_CRITICAL(&lock);
    return state;
}
bool dl_ble_active(void) { return (dl_radio_owner() & DL_RADIO_BLE) != 0; }
static dl_radio_heap_t radio_heap(void)
{
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    return (dl_radio_heap_t){
        .internal_free = heap_caps_get_free_size(internal),
        .internal_block = heap_caps_get_largest_free_block(internal),
        .dma_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
    };
}
static void request_paired_stop(const char *reason)
{
    const char *empty = NULL;
    atomic_compare_exchange_strong(&paired_stop, &empty, reason);
}
static bool stop_waiting(void)
{
    portENTER_CRITICAL(&lock);
    bool off = pending && inbox.action == DL_BT_OFF;
    portEXIT_CRITICAL(&lock);
    return off;
}
static const char *paired_failure(void)
{
    if (paired_station_lost()) return N_("Wi-Fi changed / Bluetooth ended");
    return atomic_load(&paired_stop);
}
static bool storage(void)
{
    if (!guard) guard = xSemaphoreCreateMutex();
    if (!shared) shared = heap_caps_calloc(1, sizeof(*shared), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!shared) shared = calloc(1, sizeof(*shared));
    return guard && shared;
}
static dl_ble_state_t state_now(void)
{
    hold();
    dl_ble_state_t state = view.state;
    release();
    return state;
}
static dl_ble_addr_t from_nimble(const ble_addr_t *a)
{
    dl_ble_addr_t out = {.type = a->type};
    memcpy(out.bytes, a->val, 6);
    return out;
}
static ble_addr_t to_nimble(dl_ble_addr_t a)
{
    ble_addr_t out = {.type = a.type};
    memcpy(out.val, a.bytes, 6);
    return out;
}
static void *link_tag(void)
{
    return (void *)(uintptr_t)view.link_id;
}
static bool current_link(uint16_t handle, void *tag)
{
    return view.state == DL_BLE_CONNECTED &&
           dl_radio_gatt_same_link(view.link_id, conn, (uint32_t)(uintptr_t)tag, handle) &&
           (!view.wifi_paired || !paired_failure());
}
static void show_value(uint16_t handle, const uint8_t *data, uint16_t total)
{
    uint16_t kept = total < BLE_VALUE_MAX ? total : BLE_VALUE_MAX;
    memset(view.value, 0, sizeof(view.value));
    memcpy(view.value, data, kept);
    view.value_handle = handle;
    view.value_len = (uint8_t)kept;
    view.value_truncated = total > BLE_VALUE_MAX;
}
static void show_mbuf(uint16_t handle, const struct os_mbuf *om)
{
    uint8_t data[BLE_VALUE_MAX];
    uint16_t total = OS_MBUF_PKTLEN(om), kept = total < BLE_VALUE_MAX ? total : BLE_VALUE_MAX;
    if (os_mbuf_copydata(om, 0, kept, data)) kept = total = 0;
    show_value(handle, data, total < kept ? kept : total);
}
static void clear_link(void)
{
    reset_messages(&shared->messages);
    view.svc_count = view.chr_count = 0;
    memset(view.services, 0, sizeof(view.services));
    memset(view.chars, 0, sizeof(view.chars));
    memset(view.value, 0, sizeof(view.value));
    memset(&view.peer, 0, sizeof(view.peer));
    view.busy = view.encrypted = view.bonded = view.peripheral = view.listening = false;
    view.more_services = view.more_chars = view.value_truncated = false;
    view.pairing = DL_PAIR_NONE;
    view.passkey = 0;
    view.value_len = 0;
    view.received = view.echo_reads = view.echo_writes = view.echo_notifies = 0;
    view.value_handle = view.service_start = view.mtu = 0;
    memset(subscriptions, 0, sizeof(subscriptions));
    memset(chr_def, 0, sizeof(chr_def));
    chr_overflow = service_end = 0;
}
static void load_bonds(void)
{
    ble_addr_t peers[BLE_BOND_MAX];
    int count = 0;
    if (ble_store_util_bonded_peers(peers, &count, BLE_BOND_MAX) != 0) count = 0;
    hold();
    memset(view.bonds, 0, sizeof(view.bonds));
    view.bond_count = (uint8_t)count;
    for (int i = 0; i < count; ++i) view.bonds[i] = from_nimble(&peers[i]);
    release();
}
static bool bonded_peer(const ble_addr_t *peer)
{
    ble_addr_t peers[BLE_BOND_MAX];
    int count = 0;
    if (ble_store_util_bonded_peers(peers, &count, BLE_BOND_MAX) != 0) return false;
    for (int i = 0; i < count; ++i)
        if (!ble_addr_cmp(&peers[i], peer)) return true;
    return false;
}
/* While sharing Wi-Fi, this path can only restore the original stored key.
   NimBLE's general security initiation may fall back to new pairing. */
static int use_peer_key(const ble_addr_t *peer, uint16_t handle)
{
    struct ble_store_key_sec key = {.peer_addr = *peer};
    struct ble_store_value_sec value;
    bool found = ble_store_read_peer_sec(&key, &value) == 0 && value.ltk_present &&
                 value.key_size >= 7 && value.key_size <= 16;
    int result = !found ? BLE_HS_ENOENT : handle == BLE_HS_CONN_HANDLE_NONE ? 0 :
                 ble_gap_encryption_initiate(handle, value.key_size, value.ltk, value.ediv, value.rand_num, value.authenticated);
    /* Drop the temporary key copy before we return. */
    for (volatile uint8_t *bytes = (uint8_t *)&value; bytes < (uint8_t *)&value + sizeof(value); ++bytes)
        *bytes = 0;
    return result;
}
static int reject_store_write(int type, const union ble_store_value *value)
{
    (void)type;
    (void)value;
    return BLE_HS_ENOTSUP;
}
static int reject_store_delete(int type, const union ble_store_key *key)
{
    (void)type;
    (void)key;
    return BLE_HS_ENOTSUP;
}
static const char *att_reason(int status, const char *fallback)
{
    switch (status - BLE_HS_ERR_ATT_BASE) {
    case BLE_ATT_ERR_READ_NOT_PERMITTED: return N_("This value cannot be read");
    case BLE_ATT_ERR_WRITE_NOT_PERMITTED: return N_("This value cannot be written");
    case BLE_ATT_ERR_INSUFFICIENT_AUTHEN:
    case BLE_ATT_ERR_INSUFFICIENT_AUTHOR:
    case BLE_ATT_ERR_INSUFFICIENT_ENC: return N_("Pair with the device first");
    case BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN: return N_("The device rejected that length");
    default: return status == BLE_HS_ETIMEOUT ? N_("The device did not answer") : fallback;
    }
}

/* What a phone sees when it connects to the CoreS3. */
static const ble_uuid128_t service_uuid = BLE_UUID128_INIT(
    0xc3, 0x5d, 0x74, 0xe0, 0x21, 0x89, 0x17, 0xbc, 0xb4, 0x4a, 0xb5, 0x6b, 0x01, 0x00, 0xff, 0xa8);
static const ble_uuid128_t echo_uuid = BLE_UUID128_INIT(
    0xc3, 0x5d, 0x74, 0xe0, 0x21, 0x89, 0x17, 0xbc, 0xb4, 0x4a, 0xb5, 0x6b, 0x02, 0x00, 0xff, 0xa8);
static const ble_uuid128_t secure_uuid = BLE_UUID128_INIT(
    0xc3, 0x5d, 0x74, 0xe0, 0x21, 0x89, 0x17, 0xbc, 0xb4, 0x4a, 0xb5, 0x6b, 0x03, 0x00, 0xff, 0xa8);

static int message_access(uint16_t peer, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)arg;
    const bool paired = attr == secure_handle;
    message_t *slot = message_slot(&shared->messages, paired);
    uint8_t copy[BLE_VALUE_MAX];
    uint16_t length;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        hold();
        // The stack also reads the value itself when it sends a notification.
        bool local = peer == BLE_HS_CONN_HANDLE_NONE;
        if (view.state != DL_BLE_CONNECTED || (local ? paired : peer != conn)) {
            release();
            return BLE_ATT_ERR_UNLIKELY;
        }
        length = slot->length;
        memcpy(copy, slot->data, length);
        if (!local) {
            ++view.echo_reads;
            publish();
        }
        release();
        return os_mbuf_append(ctxt->om, copy, length) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (OS_MBUF_PKTLEN(ctxt->om) > BLE_VALUE_MAX) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if (ble_hs_mbuf_to_flat(ctxt->om, copy, sizeof(copy), &length)) return BLE_ATT_ERR_UNLIKELY;
    hold();
    if (view.state != DL_BLE_CONNECTED || peer != conn) {
        release();
        return BLE_ATT_ERR_UNLIKELY;
    }
    set_message(slot, copy, (uint8_t)length);
    show_value(attr, copy, length);
    ++view.echo_writes;
    ++view.received;
    note(paired ? N_("Paired message received") : N_("Message received"));
    publish();
    release();
    if (!paired) ble_gatts_chr_updated(echo_handle);
    return 0;
}
static int battery_access(uint16_t peer, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)peer;
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    int level = battery_level;
    uint8_t percent = level < 0 ? 0 : level > 100 ? 100 : (uint8_t)level;
    return os_mbuf_append(ctxt->om, &percent, 1) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}
static int text_access(uint16_t peer, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)peer;
    (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    const char *text = arg ? arg : esp_app_get_description()->version;
    return os_mbuf_append(ctxt->om, text, strlen(text)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}
static int model_access(uint16_t peer, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)arg;
#ifdef CONFIG_DAYLIGHT_EMODOT
    return text_access(peer, attr, ctxt, "EMO-Dot 1.8");
#else
    return text_access(peer, attr, ctxt, board_is_cores3se() ? "CoreS3 SE" : "CoreS3");
#endif
}
static const struct ble_gatt_svc_def offered[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &service_uuid.u,
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = &echo_uuid.u,
              .access_cb = message_access,
              .val_handle = &echo_handle,
              .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP |
                       BLE_GATT_CHR_F_NOTIFY},
             {.uuid = &secure_uuid.u,
              .access_cb = message_access,
              .val_handle = &secure_handle,
              .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE |
                       BLE_GATT_CHR_F_WRITE_ENC},
             {0}}},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = BLE_UUID16_DECLARE(0x180F),
     .characteristics =
         (struct ble_gatt_chr_def[]){{.uuid = BLE_UUID16_DECLARE(0x2A19),
                                      .access_cb = battery_access,
                                      .val_handle = &battery_handle,
                                      .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},
                                     {0}}},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = BLE_UUID16_DECLARE(0x180A),
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = BLE_UUID16_DECLARE(0x2A29), .access_cb = text_access, .arg =
#ifdef CONFIG_DAYLIGHT_EMODOT
                 (void *)"VIEWESMART",
#else
                 (void *)"M5Stack",
#endif
              .flags = BLE_GATT_CHR_F_READ},
             {.uuid = BLE_UUID16_DECLARE(0x2A24), .access_cb = model_access,
              .flags = BLE_GATT_CHR_F_READ},
             {.uuid = BLE_UUID16_DECLARE(0x2A26), .access_cb = text_access, .flags = BLE_GATT_CHR_F_READ},
             {0}}},
    {0}};

static int gap_event(struct ble_gap_event *event, void *arg);

static void advertise(void)
{
    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields fields = {0}, extra = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)name;
    fields.name_len = (uint8_t)strlen(name);
    fields.name_is_complete = 1;
    extra.uuids128 = &service_uuid;
    extra.num_uuids128 = 1;
    extra.uuids128_is_complete = 1;
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                        .itvl_min = 160,
                                        .itvl_max = 240};
    int rc = ble_gap_adv_set_fields(&fields);
    if (!rc) rc = ble_gap_adv_rsp_set_fields(&extra);
    if (!rc) rc = ble_gap_adv_start(own_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    hold();
    if (!rc || rc == BLE_HS_EALREADY) {
        view.state = DL_BLE_ADVERTISING;
        view.visible = true;
        snprintf(view.notice, sizeof(view.notice), tr("Phones can connect to %.20s"), view.name);
    } else {
        want_adv = view.visible = false;
        view.state = DL_BLE_READY;
        note(N_("Could not become visible"));
    }
    publish();
    release();
}

static int on_service(uint16_t handle, const struct ble_gatt_error *error, const struct ble_gatt_svc *service,
                      void *tag)
{
    hold();
    if (current_link(handle, tag)) {
        if (error->status == 0 && service) {
            if (view.svc_count < BLE_SVC_MAX) {
                dl_ble_svc_t *slot = &view.services[view.svc_count++];
                slot->start = service->start_handle;
                slot->end = service->end_handle;
                ble_uuid_to_str(&service->uuid.u, slot->uuid);
            } else
                view.more_services = true;
        } else {
            view.busy = false;
            note(error->status != BLE_HS_EDONE ? att_reason(error->status, N_("Could not read the services"))
                 : view.svc_count              ? N_("Choose a service")
                                               : N_("This device offers no services"));
            publish();
        }
    }
    release();
    return 0;
}
static int on_characteristic(uint16_t handle, const struct ble_gatt_error *error,
                             const struct ble_gatt_chr *chr, void *tag)
{
    hold();
    if (current_link(handle, tag)) {
        if (error->status == 0 && chr) {
            if (view.chr_count < BLE_CHR_MAX) {
                chr_def[view.chr_count] = chr->def_handle;
                dl_ble_chr_t *slot = &view.chars[view.chr_count++];
                slot->handle = chr->val_handle;
                slot->properties = chr->properties;
                ble_uuid_to_str(&chr->uuid.u, slot->uuid);
                for (int i = 0; i < SUBSCRIPTIONS; ++i)
                    if (subscriptions[i] == chr->val_handle) slot->subscribed = true;
            } else {
                if (!chr_overflow) chr_overflow = chr->def_handle;
                view.more_chars = true;
            }
        } else {
            view.busy = false;
            note(error->status != BLE_HS_EDONE ? att_reason(error->status, N_("Could not read this service"))
                 : view.chr_count              ? N_("Choose a value")
                                               : N_("This service has no values"));
            publish();
        }
    }
    release();
    return 0;
}
static int on_read(uint16_t handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *tag)
{
    hold();
    if (current_link(handle, tag)) {
        view.busy = false;
        if (error->status == 0 && attr) {
            show_mbuf(attr->handle, attr->om);
            note(N_("Value read"));
        } else
            note(att_reason(error->status, N_("Could not read the value")));
        publish();
    }
    release();
    return 0;
}
static int on_reread(uint16_t handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *tag)
{
    hold();
    if (current_link(handle, tag)) {
        view.busy = false;
        if (error->status == 0 && attr) show_mbuf(attr->handle, attr->om);
        publish();
    }
    release();
    return 0;
}
static int on_write(uint16_t handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *tag)
{
    uint16_t readable = 0;
    hold();
    if (current_link(handle, tag)) {
        view.busy = false;
        note(error->status == 0 ? N_("Value written") : att_reason(error->status, N_("Could not write the value")));
        for (unsigned i = 0; error->status == 0 && attr && i < view.chr_count; ++i)
            if (view.chars[i].handle == attr->handle && (view.chars[i].properties & DL_BLE_READ))
                readable = attr->handle;
        view.busy = readable != 0;
        publish();
    }
    release();
    // Show what the device now holds, which is not always what was sent.
    if (readable && ble_gattc_read(handle, readable, on_reread, tag) != 0) {
        hold();
        if (current_link(handle, tag)) {
            view.busy = false;
            publish();
        }
        release();
    }
    return 0;
}
static int on_switch(uint16_t handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *tag)
{
    (void)attr;
    hold();
    if (current_link(handle, tag)) {
        view.busy = false;
        if (error->status == 0) {
            int spare = -1;
            for (int i = 0; i < SUBSCRIPTIONS; ++i) {
                if (subscriptions[i] == change.chr) subscriptions[i] = 0;
                if (!subscriptions[i] && spare < 0) spare = i;
            }
            if (change.enable && spare >= 0) subscriptions[spare] = change.chr;
            for (unsigned i = 0; i < view.chr_count; ++i)
                if (view.chars[i].handle == change.chr) view.chars[i].subscribed = change.enable;
            note(change.enable ? N_("Live updates on") : N_("Live updates off"));
        } else
            note(att_reason(error->status, N_("Could not change live updates")));
        publish();
    }
    release();
    return 0;
}
static int on_descriptor(uint16_t handle, const struct ble_gatt_error *error, uint16_t value_handle,
                         const struct ble_gatt_dsc *descriptor, void *tag)
{
    (void)value_handle;
    hold();
    bool live = current_link(handle, tag);
    release();
    if (!live) return 0;
    if (error->status == 0 && descriptor) {
        if (!change.cccd && !ble_uuid_cmp(&descriptor->uuid.u, BLE_UUID16_DECLARE(0x2902)))
            change.cccd = descriptor->handle;
        return 0;
    }
    if (change.cccd) {
        uint8_t setting[2] = {change.enable ? (change.properties & DL_BLE_NOTIFY ? 1 : 2) : 0, 0};
        if (!ble_gattc_write_flat(handle, change.cccd, setting, sizeof(setting), on_switch, tag)) return 0;
    }
    hold();
    view.busy = false;
    note(change.cccd ? N_("Could not change live updates") : N_("This value has no live updates"));
    publish();
    release();
    return 0;
}

static void on_report(const struct ble_gap_disc_desc *report)
{
    struct ble_hs_adv_fields fields;
    bool parsed = ble_hs_adv_parse_fields(&fields, report->data, report->length_data) == 0;
    bool named = parsed && fields.name && fields.name_len;
    dl_ble_addr_t address = from_nimble(&report->addr);
    hold();
    if (view.state != DL_BLE_SCANNING) {
        release();
        return;
    }
    int index = -1, weakest = -1;
    for (int i = 0; i < view.near_count; ++i) {
        const dl_ble_peer_t *peer = &view.near[i];
        if (!memcmp(&peer->addr, &address, sizeof(address))) index = i;
        if (!peer->name[0] && (weakest < 0 || peer->rssi < view.near[weakest].rssi)) weakest = i;
    }
    if (index < 0) {
        // When the list is full only anonymous beacons give way: always to a
        // named device, and to another beacon that is clearly closer.
        if (view.near_count < BLE_NEAR_MAX)
            index = view.near_count++;
        else if (weakest >= 0 && (named || report->rssi > view.near[weakest].rssi + 6))
            index = weakest;
        if (index < 0) {
            release();
            return;
        }
        memset(&view.near[index], 0, sizeof(view.near[index]));
        view.near[index].addr = address;
        view.near[index].maker = BLE_NO_MAKER;
    }
    dl_ble_peer_t *peer = &view.near[index];
    peer->rssi = report->rssi;
    if (report->event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
        report->event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND)
        peer->connectable = true;
    if (named) {
        char name[sizeof(peer->name)];
        dl_ble_clean_name(fields.name, fields.name_len, name, sizeof(name));
        // Addresses are compared with memcmp elsewhere, so the tail stays zeroed.
        if (name[0]) {
            memset(peer->name, 0, sizeof(peer->name));
            memcpy(peer->name, name, strlen(name));
        }
    }
    if (parsed && fields.mfg_data && fields.mfg_data_len >= 2)
        peer->maker = (uint16_t)(fields.mfg_data[0] | fields.mfg_data[1] << 8);
    release(); // Published by the worker a few times a second.
}
static void order_nearby(void)
{
    // Named devices first, then by signal. Runs once a scan ends so rows do
    // not move under a finger while results are still arriving.
    for (int i = 1; i < view.near_count; ++i) {
        dl_ble_peer_t moving = view.near[i];
        int j = i;
        while (j > 0) {
            const dl_ble_peer_t *above = &view.near[j - 1];
            bool before = !!moving.name[0] != !!above->name[0] ? moving.name[0] != 0 : moving.rssi > above->rssi;
            if (!before) break;
            view.near[j] = *above;
            --j;
        }
        view.near[j] = moving;
    }
}
static const char *drop_reason(int reason)
{
    switch (reason - BLE_HS_ERR_HCI_BASE) {
    case BLE_ERR_REM_USER_CONN_TERM: return N_("The other device disconnected");
    case BLE_ERR_CONN_TERM_LOCAL: return N_("Disconnected");
    case BLE_ERR_CONN_SPVN_TMO:
    case BLE_ERR_CONN_ESTABLISHMENT: return N_("Connection lost");
    case BLE_ERR_CONN_TERM_MIC:
    case BLE_ERR_PINKEY_MISSING: return N_("Pairing is out of date / forget it and pair again");
    case BLE_ERR_AUTH_FAIL: return N_("Pairing was refused");
    default: return N_("Disconnected");
    }
}

static void discover_services(uint16_t handle, void *tag)
{
    if (ble_gattc_disc_all_svcs(handle, on_service, tag)) {
        hold();
        if (current_link(handle, tag)) {
            view.busy = false;
            note(N_("Connected / services unavailable"));
            publish();
        }
        release();
    }
}

/* Shared mode is a central-only, read-only session using a saved peer key.
   A successful link-layer connect never exposes an unauthenticated GATT link. */
static int paired_gap(struct ble_gap_event *event)
{
    struct ble_gap_conn_desc link;
    uint16_t handle;
    bool found, valid;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            request_paired_stop(N_("Paired device did not connect"));
            return 0;
        }
        handle = event->connect.conn_handle;
        found = ble_gap_conn_find(handle, &link) == 0;
        hold();
        valid = view.state == DL_BLE_CONNECTING && conn == BLE_HS_CONN_HANDLE_NONE &&
                !paired_failure() && found && link.role == BLE_GAP_ROLE_MASTER &&
                dl_radio_interval_ok(link.conn_itvl, link.conn_itvl) &&
                !ble_addr_cmp(&expected_peer, &link.peer_id_addr);
        if (valid) {
            conn = handle;
            note(N_("Checking saved pairing"));
            publish();
        }
        release();
        if (!valid) {
            request_paired_stop(N_("Saved pairing could not be verified"));
            return 0;
        }
        int rc = use_peer_key(&link.peer_id_addr, handle);
        if (rc && rc != BLE_HS_EALREADY)
            request_paired_stop(N_("Saved pairing could not be verified"));
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        handle = event->enc_change.conn_handle;
        found = ble_gap_conn_find(handle, &link) == 0;
        hold();
        valid = !paired_failure() && handle == conn && event->enc_change.status == 0 && found &&
                link.sec_state.encrypted && link.sec_state.bonded &&
                !ble_addr_cmp(&expected_peer, &link.peer_id_addr);
        void *tag = NULL;
        if (!valid) request_paired_stop(N_("Saved pairing could not be verified"));
        else if (view.state == DL_BLE_CONNECTING) {
            clear_link();
            view.state = DL_BLE_CONNECTED;
            view.peer = from_nimble(&link.peer_id_addr);
            view.encrypted = view.bonded = view.busy = true;
            tag = link_tag();
            note(N_("Connected / reading services"));
            publish();
        }
        release();
        if (tag) discover_services(handle, tag);
        return 0;
    }
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ: {
        const struct ble_gap_upd_params *params = event->conn_update_req.peer_params;
        return dl_radio_interval_ok(params->itvl_min, params->itvl_max) ? 0 : BLE_ERR_CONN_PARMS;
    }
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (event->conn_update.status == 0 &&
            (ble_gap_conn_find(event->conn_update.conn_handle, &link) != 0 ||
             !dl_radio_interval_ok(link.conn_itvl, link.conn_itvl)))
            request_paired_stop(N_("BLE link requested a faster interval"));
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        hold();
        if (event->disconnect.conn.conn_handle == conn) {
            conn = BLE_HS_CONN_HANDLE_NONE;
            request_paired_stop(drop_reason(event->disconnect.reason));
        }
        release();
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        request_paired_stop(N_("Saved pairing could not be verified"));
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        request_paired_stop(N_("Saved pairing could not be verified"));
        return 0;
    default:
        return 0;
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (reset_required) return event->type == BLE_GAP_EVENT_REPEAT_PAIRING ? BLE_GAP_REPEAT_PAIRING_IGNORE
                               : event->type == BLE_GAP_EVENT_CONN_UPDATE_REQ ||
                                 event->type == BLE_GAP_EVENT_L2CAP_UPDATE_REQ ? BLE_ERR_CONN_PARMS : 0;
    if (paired_radio()) return paired_gap(event);
    struct ble_gap_conn_desc link;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        on_report(&event->disc);
        return 0;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        hold();
        if (view.state == DL_BLE_SCANNING) {
            view.state = DL_BLE_READY;
            order_nearby();
            note(view.near_count ? N_("Tap a device to connect") : N_("No devices found nearby"));
        }
        publish();
        release();
        return 0;
    case BLE_GAP_EVENT_CONNECT: {
        bool up = event->connect.status == 0 && ble_gap_conn_find(event->connect.conn_handle, &link) == 0;
        bool central = up && link.role == BLE_GAP_ROLE_MASTER;
        bool known = up && bonded_peer(&link.peer_id_addr);
        void *tag = NULL;
        hold();
        clear_link();
        if (up) {
            conn = event->connect.conn_handle;
            view.state = DL_BLE_CONNECTED;
            ++view.link_id;
            view.peripheral = !central;
            view.peer = from_nimble(&link.peer_id_addr);
            view.busy = central;
            tag = link_tag();
            note(central ? N_("Connected / reading services") : N_("A device connected"));
        } else {
            conn = BLE_HS_CONN_HANDLE_NONE;
            view.state = DL_BLE_READY;
            note(event->connect.status == BLE_HS_ETIMEOUT ? N_("The device did not answer")
                 : event->connect.status == BLE_HS_EAPP   ? N_("Connection canceled")
                                                          : N_("Could not connect"));
        }
        publish();
        release();
        if (central) {
            ble_gattc_exchange_mtu(conn, NULL, NULL);
            if (known) ble_gap_security_initiate(conn);
            discover_services(conn, tag);
        } else if (!up && want_adv)
            advertise();
        return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT:
        hold();
        conn = BLE_HS_CONN_HANDLE_NONE;
        clear_link();
        view.state = DL_BLE_READY;
        note(drop_reason(event->disconnect.reason));
        publish();
        release();
        if (want_adv) advertise();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (want_adv)
            advertise();
        else {
            hold();
            if (view.state == DL_BLE_ADVERTISING) view.state = DL_BLE_READY;
            publish();
            release();
        }
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        bool found = ble_gap_conn_find(event->enc_change.conn_handle, &link) == 0;
        load_bonds();
        hold();
        view.pairing = DL_PAIR_NONE;
        view.passkey = 0;
        if (event->enc_change.status == 0 && found) {
            view.encrypted = link.sec_state.encrypted;
            view.bonded = link.sec_state.bonded;
            view.peer = from_nimble(&link.peer_id_addr);
            note(view.bonded ? N_("Paired / link encrypted") : N_("Link encrypted"));
        } else
            note(N_("Pairing did not finish"));
        publish();
        release();
        return 0;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io reply = {.action = event->passkey.params.action};
        uint32_t code = 0;
        dl_pair_kind_t kind = DL_PAIR_NONE;
        if (reply.action == BLE_SM_IOACT_DISP) {
            do code = esp_random() & 0xFFFFF; while (code > 999999);
            reply.passkey = code;
            ble_sm_inject_io(event->passkey.conn_handle, &reply);
            kind = DL_PAIR_DISPLAY;
        } else if (reply.action == BLE_SM_IOACT_NUMCMP) {
            code = event->passkey.params.numcmp;
            kind = DL_PAIR_COMPARE;
        } else if (reply.action == BLE_SM_IOACT_INPUT)
            kind = DL_PAIR_INPUT;
        hold();
        view.pairing = kind;
        view.passkey = code;
        note(kind == DL_PAIR_DISPLAY   ? N_("Type this code on the other device")
             : kind == DL_PAIR_COMPARE ? N_("Check that both codes match")
             : kind == DL_PAIR_INPUT   ? N_("Enter the code from the other device")
                                       : N_("This pairing method is not supported"));
        publish();
        release();
        return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // The peer lost its copy of the keys. Start again from a clean bond.
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &link) == 0)
            ble_store_util_delete_peer(&link.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_NOTIFY_RX:
        hold();
        if (event->notify_rx.conn_handle == conn) {
            show_mbuf(event->notify_rx.attr_handle, event->notify_rx.om);
            ++view.received;
        }
        release();
        return 0;
    case BLE_GAP_EVENT_NOTIFY_TX:
        if (event->notify_tx.attr_handle == echo_handle && event->notify_tx.status == 0) {
            hold();
            if (event->notify_tx.conn_handle == conn) ++view.echo_notifies;
            release();
        }
        return 0;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == echo_handle) {
            hold();
            if (event->subscribe.conn_handle == conn && view.state == DL_BLE_CONNECTED) {
                view.listening = event->subscribe.cur_notify || event->subscribe.cur_indicate;
                note(view.listening ? N_("The other device is listening for messages") : N_("A device connected"));
                publish();
            }
            release();
        }
        return 0;
    case BLE_GAP_EVENT_MTU:
        hold();
        if (event->mtu.conn_handle == conn) view.mtu = event->mtu.value;
        release();
        return 0;
    case BLE_GAP_EVENT_IDENTITY_RESOLVED:
        if (ble_gap_conn_find(event->identity_resolved.conn_handle, &link) == 0) {
            hold();
            view.peer = from_nimble(&link.peer_id_addr);
            publish();
            release();
        }
        return 0;
    default:
        return 0;
    }
}

static void on_sync(void)
{
    if (reset_required) return;
    uint8_t address[6] = {0};
    ble_hs_util_ensure_addr(0);
    if (ble_hs_id_infer_auto(0, &own_type)) own_type = BLE_OWN_ADDR_PUBLIC;
    ble_hs_id_copy_addr(own_type, address, NULL);
    char name[sizeof(view.name)];
    snprintf(name, sizeof(name), "Daylight-%02X%02X", address[1], address[0]);
    ble_svc_gap_device_name_set(name);
    hold();
    view.self.type = own_type;
    memcpy(view.self.bytes, address, 6);
    memcpy(view.name, name, sizeof(name));
    if (!reset_required && view.state != DL_BLE_STARTING && view.state != DL_BLE_STOPPING) {
        // The controller restarted underneath an active session.
        conn = BLE_HS_CONN_HANDLE_NONE;
        clear_link();
        want_adv = view.visible = false;
        view.state = DL_BLE_READY;
        note(N_("Bluetooth restarted"));
        if (paired_radio()) request_paired_stop(N_("Bluetooth restarted"));
        publish();
    }
    release();
    synced = true;
}
static void on_reset(int reason)
{
    (void)reason;
    synced = false;
}
static void host_task(void *unused)
{
    (void)unused;
    nimble_port_run();
    host_exited = true;
    vTaskDelete(NULL);
}

/* IDF's stop waits without a deadline for a response from the host queue.
   Delegate that wait. A timed-out SDK task keeps its resources until reboot. */
static void sdk_stop(void *unused)
{
    (void)unused;
    int64_t until = esp_timer_get_time() + HOST_STOP_WAIT_MS * 1000LL;
    int result = nimble_port_stop();
    if (result == ESP_OK) {
        while (!host_exited && esp_timer_get_time() < until) vTaskDelay(pdMS_TO_TICKS(20));
        result = host_exited ? nimble_port_deinit() : ESP_ERR_TIMEOUT;
    }
    stop_result = result;
    vTaskDelete(NULL);
}

static bool stop_host(void)
{
    stop_result = STOP_PENDING;
    int64_t until = esp_timer_get_time() + HOST_STOP_WAIT_MS * 1000LL;
    bool started = xTaskCreate(sdk_stop, "ble_stop", 4096, NULL, 4, NULL) == pdPASS;
    for (;;) {
        int result = stop_result;
        dl_radio_stop_t state = dl_radio_stop_state(started, result != STOP_PENDING, result == ESP_OK,
                                                    esp_timer_get_time() >= until);
        if (state != DL_STOP_PENDING) return state == DL_STOP_COMPLETE;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void radio_reset_needed(void)
{
    reset_required = true;
    hold();
    clear_link();
    view.visible = view.wifi_paired = false;
    view.state = DL_BLE_FAULT;
    note(N_("Restart to reset Bluetooth"));
    publish();
    release();
}
static void power_off(const char *reason)
{
    if (reset_required) return;
    if (host_up) {
        hold();
        view.state = DL_BLE_STOPPING;
        publish();
        release();
        want_adv = false;
        if (!stop_host()) {
            radio_reset_needed(); // A partly deinitialized radio still owns the controller.
            return;
        }
        host_up = false;
    }
    synced = false;
    conn = BLE_HS_CONN_HANDLE_NONE;
    atomic_store(&paired_stop, NULL);
    paired_deadline = 0;
    hold();
    clear_link();
    view.near_count = view.bond_count = 0;
    memset(view.near, 0, sizeof(view.near));
    memset(view.bonds, 0, sizeof(view.bonds));
    view.visible = view.wifi_paired = false;
    view.state = DL_BLE_OFF;
    note(reason);
    dl_radio_release(DL_RADIO_BLE);
    publish();
    release();
}
static bool power_on(bool paired)
{
    if (host_up) return true;
    if (paired && !dl_radio_paired_available()) {
        say(N_("Join a Wi-Fi network first"));
        return false;
    }
    if (paired && netupdate_busy()) {
        say(N_("Finish firmware update before paired Bluetooth"));
        return false;
    }
    if (paired && !dl_radio_heap_for_start(radio_heap())) {
        say(N_("Low memory / paired BLE unavailable"));
        return false;
    }
    if (!(paired ? claim_paired_radio() : dl_radio_claim(DL_RADIO_BLE))) {
        say(paired ? N_("Join a Wi-Fi network first") : N_("Turn Wi-Fi off to use Bluetooth"));
        return false;
    }
    hold();
    view.wifi_paired = paired;
    view.state = DL_BLE_STARTING;
    note(N_("Starting Bluetooth"));
    publish();
    release();
    synced = false;
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
#if defined(CONFIG_BT_CONTROLLER_ENABLED)
        if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE) {
            radio_reset_needed();
            return false;
        }
#endif
        char text[96];
        snprintf(text, sizeof(text), tr("Bluetooth could not start (%d)"), (int)err);
        power_off(text);
        return false;
    }
    host_up = true;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_KEYBOARD_DISP;
    ble_hs_cfg.sm_bonding = !paired;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = 0;
    if (!paired) {
        rc = ble_gatts_count_cfg(offered);
        if (!rc) rc = ble_gatts_add_svcs(offered);
    }
    ble_svc_gap_device_name_set("Daylight");
    ble_store_config_init();
    if (paired) {
        ble_hs_cfg.store_write_cb = reject_store_write;
        ble_hs_cfg.store_delete_cb = reject_store_delete;
    }
    host_exited = false;
    if (xTaskCreatePinnedToCore(host_task, "nimble_host", NIMBLE_HS_STACK_SIZE, NULL,
                                configMAX_PRIORITIES - 4, NULL, NIMBLE_CORE) != pdPASS) {
        /* Never call the host-queue stop if no task entered that queue. */
        radio_reset_needed();
        return false;
    }
    const char *failed = NULL;
    for (int i = 0; !synced && i < 250; ++i) {
        if (paired && (failed = paired_failure())) break;
        if (stop_waiting()) {
            failed = N_("Bluetooth off");
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (failed || rc || !synced) {
        power_off(failed ? failed : rc ? N_("Bluetooth services could not start") : N_("Bluetooth did not start"));
        return false;
    }
    if (paired && !dl_radio_heap_for_run(radio_heap(), netupdate_busy())) {
        power_off(N_("Bluetooth ended to free memory"));
        return false;
    }
    load_bonds();
    hold();
    bool empty = paired && !view.bond_count;
    if (!empty) {
        view.state = DL_BLE_READY;
        note(paired ? N_("Wi-Fi stays connected") : N_("Bluetooth ready"));
        publish();
    }
    release();
    if (empty) {
        power_off(N_("Pair a device with Wi-Fi off first"));
        return false;
    }
    if (paired) paired_deadline = esp_timer_get_time() + 45000000;
    battery_sent = -1;
    return true;
}
static void begin_scan(bool passive)
{
    dl_ble_state_t state = state_now();
    if (state == DL_BLE_CONNECTED || state == DL_BLE_CONNECTING) {
        say(N_("Disconnect before scanning"));
        return;
    }
    if (state == DL_BLE_ADVERTISING) {
        want_adv = false;
        ble_gap_adv_stop();
    }
    if (state == DL_BLE_SCANNING) ble_gap_disc_cancel();
    struct ble_gap_disc_params params = {.itvl = 160, .window = 80, .passive = passive};
    int rc = ble_gap_disc(own_type, 15000, &params, gap_event, NULL);
    hold();
    view.visible = false;
    if (rc) {
        view.state = DL_BLE_READY;
        note(N_("The scan could not start"));
    } else {
        view.state = DL_BLE_SCANNING;
        view.near_count = 0;
        memset(view.near, 0, sizeof(view.near));
        note(passive ? N_("Listening for nearby devices") : N_("Scanning for nearby devices"));
    }
    publish();
    release();
}
static void begin_connect(dl_ble_addr_t address)
{
    dl_ble_state_t state = state_now();
    if (state == DL_BLE_CONNECTED || state == DL_BLE_CONNECTING) {
        say(N_("Disconnect the current device first"));
        return;
    }
    if (state == DL_BLE_SCANNING) ble_gap_disc_cancel();
    if (state == DL_BLE_ADVERTISING) {
        want_adv = false;
        ble_gap_adv_stop();
    }
    ble_addr_t peer = to_nimble(address);
    bool paired = paired_radio();
    if (paired && use_peer_key(&peer, BLE_HS_CONN_HANDLE_NONE)) {
        say(N_("Pair a device with Wi-Fi off first"));
        return;
    }
    const struct ble_gap_conn_params low_duty = {
        .scan_itvl = 160, .scan_window = 24,
        .itvl_min = DL_RADIO_CONN_MIN, .itvl_max = DL_RADIO_CONN_MAX,
        .supervision_timeout = 400, .max_ce_len = 10,
    };
    hold();
    if (paired) {
        expected_peer = peer;
        ++view.link_id;
        view.state = DL_BLE_CONNECTING;
        view.peer = address;
        note(N_("Connecting"));
        publish();
    }
    release();
    int rc = ble_gap_connect(own_type, &peer, 10000, paired ? &low_duty : NULL, gap_event, NULL);
    if (paired) {
        if (rc) request_paired_stop(N_("The connection could not start"));
        paired_deadline = esp_timer_get_time() + 15000000;
        return;
    }
    hold();
    view.visible = false;
    if (rc) {
        view.state = DL_BLE_READY;
        note(N_("The connection could not start"));
    } else {
        if (state == DL_BLE_SCANNING) order_nearby();
        view.state = DL_BLE_CONNECTING;
        view.peer = address;
        note(N_("Connecting"));
    }
    publish();
    release();
}
static void link_request(const dl_ble_request_t *r)
{
    hold();
    uint16_t handle = conn;
    if (handle == BLE_HS_CONN_HANDLE_NONE || !link_matches(r, &view) ||
        !current_link(handle, link_tag())) {
        if (handle == BLE_HS_CONN_HANDLE_NONE && r->link_id == view.link_id) {
            note(N_("Connect to a device first"));
            publish();
        }
        release();
        return;
    }
    if (r->action == DL_BT_SEND) {
        set_message(&shared->messages.open, r->value, r->length);
        note(N_("Message sent"));
        publish();
        release();
        // NimBLE reads the current open value when it sends. A link change
        // clears the old value before that read can serve a different peer.
        ble_gatts_chr_updated(echo_handle);
        return;
    }
    void *tag = link_tag();
    dl_pair_kind_t kind = view.pairing;
    int index = -1;
    uint16_t start = 0, end = 0;
    uint8_t properties = 0;
    if (r->action == DL_BT_CHARS) {
        for (unsigned i = 0; i < view.svc_count; ++i)
            if (view.services[i].start == r->handle) {
                start = view.services[i].start;
                end = view.services[i].end;
            }
    } else {
        for (unsigned i = 0; i < view.chr_count; ++i)
            if (view.chars[i].handle == r->handle) index = (int)i;
        if (index >= 0) {
            properties = view.chars[index].properties;
            end = (unsigned)index + 1 < view.chr_count ? chr_def[index + 1] - 1
                  : chr_overflow                       ? chr_overflow - 1
                                                       : service_end;
        }
    }
    const char *const progress[] = {
        N_("Reading services"), N_("Reading this service"), N_("Reading"), N_("Writing"),
        N_("Turning live updates on"), N_("Turning live updates off")
    };
    bool procedure = r->action >= DL_BT_SERVICES && r->action <= DL_BT_UNSUBSCRIBE;
    bool no_reply = r->action == DL_BT_WRITE && index >= 0 && !(properties & DL_BLE_WRITE) &&
                    (properties & DL_BLE_WRITE_NR);
    bool waits = procedure && !no_reply;
    const char *invalid = NULL;
    if (r->action == DL_BT_CHARS && !start)
        invalid = N_("Service unavailable");
    else if (view.wifi_paired && r->action == DL_BT_READ && (index < 0 || !(properties & DL_BLE_READ)))
        invalid = N_("This value cannot be read or changed.");
    else if ((r->action == DL_BT_SUBSCRIBE || r->action == DL_BT_UNSUBSCRIBE) &&
             (index < 0 || !(properties & (DL_BLE_NOTIFY | DL_BLE_INDICATE)) || end <= r->handle))
        invalid = N_("This value has no live updates");
    if (invalid || (procedure && !dl_radio_gatt_reserve(&view.busy, waits))) {
        note(invalid ? invalid : N_("Still working / one moment"));
        publish();
        release();
        return;
    }
    if (waits) {
        note(progress[r->action - DL_BT_SERVICES]);
        publish();
    }
    release();
    int rc = 0;
    const char *started = NULL, *failed = N_("The request could not start");
    switch (r->action) {
    case DL_BT_SERVICES:
        hold();
        view.svc_count = view.chr_count = 0;
        memset(view.services, 0, sizeof(view.services));
        memset(view.chars, 0, sizeof(view.chars));
        view.more_services = view.more_chars = false;
        view.service_start = 0;
        release();
        rc = ble_gattc_disc_all_svcs(handle, on_service, tag);
        break;
    case DL_BT_CHARS:
        hold();
        view.chr_count = 0;
        memset(view.chars, 0, sizeof(view.chars));
        memset(chr_def, 0, sizeof(chr_def));
        view.more_chars = false;
        view.service_start = start;
        chr_overflow = 0;
        service_end = end;
        release();
        rc = ble_gattc_disc_all_chrs(handle, start, end, on_characteristic, tag);
        break;
    case DL_BT_READ:
        rc = ble_gattc_read(handle, r->handle, on_read, tag);
        break;
    case DL_BT_WRITE:
        if (no_reply) {
            rc = ble_gattc_write_no_rsp_flat(handle, r->handle, r->value, r->length);
            started = N_("Sent");
        } else {
            rc = ble_gattc_write_flat(handle, r->handle, r->value, r->length, on_write, tag);
        }
        break;
    case DL_BT_SUBSCRIBE:
    case DL_BT_UNSUBSCRIBE:
        change.chr = r->handle;
        change.cccd = 0;
        change.properties = properties;
        change.enable = r->action == DL_BT_SUBSCRIBE;
        rc = ble_gattc_disc_all_dscs(handle, r->handle, end, on_descriptor, tag);
        break;
    case DL_BT_PAIR:
        rc = ble_gap_security_initiate(handle);
        if (rc == BLE_HS_EALREADY) rc = 0;
        started = N_("Pairing / watch both screens");
        failed = N_("Pairing could not start");
        break;
    case DL_BT_APPROVE:
    case DL_BT_REJECT: {
        struct ble_sm_io reply = {0};
        bool yes = r->action == DL_BT_APPROVE;
        if (kind == DL_PAIR_COMPARE) {
            reply.action = BLE_SM_IOACT_NUMCMP;
            reply.numcmp_accept = yes;
            rc = ble_sm_inject_io(handle, &reply);
        } else if (kind == DL_PAIR_INPUT && yes) {
            reply.action = BLE_SM_IOACT_INPUT;
            reply.passkey = r->passkey;
            rc = ble_sm_inject_io(handle, &reply);
        } else if (kind != DL_PAIR_NONE && !yes)
            rc = ble_gap_terminate(handle, BLE_ERR_AUTH_FAIL);
        else {
            say(N_("Nothing to confirm"));
            return;
        }
        hold();
        if (kind != DL_PAIR_DISPLAY || !yes) {
            view.pairing = DL_PAIR_NONE;
            view.passkey = 0;
        }
        release();
        started = yes ? N_("Finishing pairing") : N_("Pairing canceled");
        failed = N_("Pairing could not continue");
        break;
    }
    default:
        return;
    }
    /* The host callback may already have run on another core. Only the
       callback finishes a submitted procedure. */
    if (waits && !rc) return;
    hold();
    if (current_link(handle, tag)) {
        if (waits) view.busy = false;
        note(rc ? failed : started);
        publish();
    }
    release();
}
static const char *paired_end_reason(void)
{
    if (reset_required || !paired_radio()) return NULL;
    const char *failed = paired_failure();
    if (failed) return failed;
    if (!dl_radio_heap_for_run(radio_heap(), netupdate_busy()))
        return N_("Bluetooth ended to free memory");
    if (paired_deadline && esp_timer_get_time() >= paired_deadline) {
        dl_ble_state_t state = state_now();
        if (state == DL_BLE_READY) return N_("Bluetooth ended / no device selected");
        if (state == DL_BLE_CONNECTING) return N_("Saved pairing could not be verified");
        paired_deadline = 0;
    }
    return NULL;
}
static void handle_request(const dl_ble_request_t *r)
{
    if (r->action == DL_BT_OFF) {
        if (paired_radio()) request_paired_stop(N_("Bluetooth off"));
        power_off(N_("Bluetooth off"));
        return;
    }
    if (reset_required) return;
    const char *ended = paired_end_reason();
    if (ended) {
        request_paired_stop(ended);
        power_off(ended);
        return;
    }
    if (paired_radio() && !paired_action_allowed(r->action)) {
        say(N_("Paired BLE is read-only"));
        return;
    }
    dl_ble_state_t state = state_now();
    if (state != DL_BLE_OFF && r->action == DL_BT_PAIRED_WITH_WIFI) {
        say(N_("Turn Bluetooth off"));
        return;
    }
    if (state == DL_BLE_OFF) {
        bool starts = r->action == DL_BT_ON || r->action == DL_BT_PAIRED_WITH_WIFI ||
                      r->action == DL_BT_SCAN_ACTIVE || r->action == DL_BT_SCAN_PASSIVE ||
                      r->action == DL_BT_ADVERTISE || r->action == DL_BT_CONNECT;
        if (!starts) {
            say(N_("Turn Bluetooth on first"));
            return;
        }
        if (!power_on(r->action == DL_BT_PAIRED_WITH_WIFI)) return;
        state = DL_BLE_READY;
    }
    switch (r->action) {
    case DL_BT_ON:
    case DL_BT_PAIRED_WITH_WIFI:
        break;
    case DL_BT_SCAN_ACTIVE:
    case DL_BT_SCAN_PASSIVE:
        begin_scan(r->action == DL_BT_SCAN_PASSIVE);
        break;
    case DL_BT_STOP_SCAN:
        if (state != DL_BLE_SCANNING) break;
        ble_gap_disc_cancel();
        hold();
        view.state = DL_BLE_READY;
        order_nearby();
        note(view.near_count ? N_("Tap a device to connect") : N_("Scan stopped"));
        publish();
        release();
        break;
    case DL_BT_CONNECT:
        begin_connect(r->addr);
        break;
    case DL_BT_DISCONNECT: {
        hold();
        bool matches = link_matches(r, &view);
        uint16_t handle = conn;
        state = view.state;
        release();
        if (!matches) break;
        if (paired_radio()) {
            request_paired_stop(N_("Bluetooth off"));
            power_off(N_("Bluetooth off"));
            break;
        }
        if (state == DL_BLE_CONNECTING) {
            ble_gap_conn_cancel();
            say(N_("Canceling"));
        } else if (state == DL_BLE_CONNECTED) {
            say(ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM) ? N_("Could not disconnect") : N_("Disconnecting"));
        }
        break;
    }
    case DL_BT_ADVERTISE:
        if (state == DL_BLE_CONNECTED || state == DL_BLE_CONNECTING) {
            say(N_("Disconnect the current device first"));
            break;
        }
        if (state == DL_BLE_SCANNING) ble_gap_disc_cancel();
        want_adv = true;
        advertise();
        break;
    case DL_BT_STOP_ADV:
        want_adv = false;
        ble_gap_adv_stop();
        hold();
        view.visible = false;
        if (view.state == DL_BLE_ADVERTISING) {
            view.state = DL_BLE_READY;
            note(N_("Hidden from phones"));
        }
        publish();
        release();
        break;
    case DL_BT_FORGET: {
        ble_addr_t peer = to_nimble(r->addr);
        int rc = ble_gap_unpair(&peer);
        load_bonds();
        say(rc ? N_("Could not remove the pairing") : N_("Pairing removed"));
        break;
    }
    default:
        link_request(r);
        break;
    }
}
static void service_task(void *unused)
{
    (void)unused;
    for (;;) {
        dl_ble_request_t request;
        portENTER_CRITICAL(&lock);
        bool have = pending;
        if (have) {
            request = inbox;
            memset(&inbox, 0, sizeof(inbox));
            pending = false;
        }
        portEXIT_CRITICAL(&lock);
        if (have) handle_request(&request);
        else {
            const char *end = paired_end_reason();
            if (end) {
                request_paired_stop(end);
                power_off(end);
            }
        }
        hold();
        publish();
        release();
        // Nothing is kept running while Bluetooth is off.
        portENTER_CRITICAL(&lock);
        bool queued = pending;
        bool finished = (!host_up || reset_required) && !queued && !creating_worker;
        if (finished) worker = NULL;
        portEXIT_CRITICAL(&lock);
        if (finished) vTaskDelete(NULL);
        if (queued) continue;
        int level = battery_level;
        if (host_up && synced && !reset_required && !paired_radio() && level != battery_sent) {
            battery_sent = level;
            ble_gatts_chr_updated(battery_handle);
        }
        uint32_t bits;
        xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(400));
    }
}
bool dl_ble_submit(const dl_ble_request_t *request)
{
    if (request->length > BLE_VALUE_MAX || reset_required) return false;
    portENTER_CRITICAL(&lock);
    if (link_action(request->action) && (!shared || !link_matches(request, &published))) {
        portEXIT_CRITICAL(&lock);
        return false;
    }
    bool create = !worker && !creating_worker;
    if (create) creating_worker = true;
    bool wait = creating_worker && !create;
    portEXIT_CRITICAL(&lock);
    if (wait) return false;
    if (create) {
        TaskHandle_t task = NULL;
        BaseType_t made = storage() ? xTaskCreate(service_task, "day_ble", 4608, NULL, 4, &task) : pdFAIL;
        portENTER_CRITICAL(&lock);
        worker = made == pdPASS ? task : NULL;
        creating_worker = false;
    } else portENTER_CRITICAL(&lock);
    TaskHandle_t target = worker;
    // Switching off always gets through; anything else waits its turn.
    bool accepted = target && (!pending || request->action == DL_BT_OFF);
    if (accepted) {
        inbox = *request;
        pending = true;
        xTaskNotify(target, EV_WAKE, eSetBits);
    }
    portEXIT_CRITICAL(&lock);
    return accepted;
}
void dl_ble_set_battery(int percent) { battery_level = percent; }

static unsigned internal_free(void)
{
    return (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static bool ask(dl_ble_action_t action)
{
    dl_ble_request_t request = {.action = action};
    for (int i = 0; i < 40; ++i) {
        if (dl_ble_submit(&request)) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}
static bool reach(dl_ble_state_t state, int milliseconds)
{
    dl_ble_view_t now;
    for (int waited = 0; waited <= milliseconds; waited += 50) {
        dl_ble_snapshot(&now);
        if (now.state == state) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}
bool ble_devicecheck(char *message, size_t capacity)
{
    dl_ble_view_t now;
    dl_ble_snapshot(&now);
    if (now.state != DL_BLE_OFF || dl_radio_owner() != DL_RADIO_FREE) {
        snprintf(message, capacity, "radio in use / turn Wi-Fi and Bluetooth off first");
        return false;
    }
    unsigned before = internal_free(), seen = 0, running = 0, cycles = 0;
    bool ready = false, scanned = false, visible = false, off = false;
    // Twice, to prove the stack can be powered down and brought back.
    for (int cycle = 0; cycle < 2; ++cycle) {
        ready = ask(DL_BT_ON) && reach(DL_BLE_READY, 9000);
        scanned = ready && ask(DL_BT_SCAN_PASSIVE) && reach(DL_BLE_SCANNING, 2000);
        if (scanned) vTaskDelay(pdMS_TO_TICKS(2500));
        dl_ble_snapshot(&now);
        if (now.near_count > seen) seen = now.near_count;
        scanned = scanned && ask(DL_BT_STOP_SCAN) && reach(DL_BLE_READY, 2000);
        visible = scanned && ask(DL_BT_ADVERTISE) && reach(DL_BLE_ADVERTISING, 3000);
        running = internal_free();
        off = ask(DL_BT_OFF) && reach(DL_BLE_OFF, 9000);
        vTaskDelay(pdMS_TO_TICKS(300));
        if (!(ready && scanned && visible && off)) break;
        ++cycles;
    }
    unsigned after = internal_free();
    bool restored = after + 4096 >= before;
    bool ok = cycles == 2 && restored;
    snprintf(message, capacity,
             "cycles=%u ready=%d scan=%d nearby=%u visible=%d off=%d name=%s heap_before=%u heap_on=%u heap_after=%u",
             cycles, ready, scanned, seen, visible, off, now.name[0] ? now.name : "-", before, running, after);
    return ok;
}
#undef view
#undef published
#else
/* Desktop build: a small scripted neighbourhood stands in for the radio so
   every screen of the Bluetooth app can be exercised. */
static dl_ble_view_t sim;
static dl_ble_addr_t sim_bonds[BLE_BOND_MAX];
static uint8_t sim_bond_count;
static void sim_note(const char *text) { snprintf(sim.notice, sizeof(sim.notice), "%s", text); }
static void sim_value(uint16_t handle, const void *data, size_t length)
{
    memset(sim.value, 0, sizeof(sim.value));
    memcpy(sim.value, data, length);
    sim.value_handle = handle;
    sim.value_len = (uint8_t)length;
}
static void sim_unlink(void)
{
    sim.svc_count = sim.chr_count = 0;
    memset(sim.services, 0, sizeof(sim.services));
    memset(sim.chars, 0, sizeof(sim.chars));
    memset(&sim.peer, 0, sizeof(sim.peer));
    memset(sim.value, 0, sizeof(sim.value));
    sim.busy = sim.encrypted = sim.bonded = sim.peripheral = sim.listening = false;
    sim.pairing = DL_PAIR_NONE;
    sim.passkey = 0;
    sim.value_len = 0;
    sim.received = sim.echo_reads = sim.echo_writes = sim.echo_notifies = 0;
    sim.value_handle = sim.service_start = 0;
}
static void sim_peer(const char *name, uint8_t tail, int rssi, bool connectable, uint16_t maker)
{
    dl_ble_peer_t *peer = &sim.near[sim.near_count++];
    memset(peer, 0, sizeof(*peer));
    peer->addr = (dl_ble_addr_t){.type = 1, .bytes = {tail, 0x5A, 0x31, 0x7C, 0x22, 0xD4}};
    snprintf(peer->name, sizeof(peer->name), "%s", name);
    peer->rssi = (int8_t)rssi;
    peer->connectable = connectable;
    peer->maker = maker;
}
static void sim_service(uint16_t start, uint16_t end, const char *uuid)
{
    dl_ble_svc_t *service = &sim.services[sim.svc_count++];
    service->start = start;
    service->end = end;
    snprintf(service->uuid, sizeof(service->uuid), "%s", uuid);
}
static void sim_char(uint16_t handle, uint8_t properties, const char *uuid)
{
    dl_ble_chr_t *chr = &sim.chars[sim.chr_count++];
    memset(chr, 0, sizeof(*chr));
    chr->handle = handle;
    chr->properties = properties;
    snprintf(chr->uuid, sizeof(chr->uuid), "%s", uuid);
}
static bool sim_stop_fails;

void dl_ble_sim_fail_stop(void) { sim_stop_fails = true; }

static void sim_power_off(const char *reason)
{
    if (sim_stop_fails) {
        sim_stop_fails = false;
        sim_unlink();
        sim.visible = sim.wifi_paired = false;
        sim.state = DL_BLE_FAULT;
        sim_note(N_("Restart to reset Bluetooth"));
        ++sim.revision;
        return;
    }
    uint32_t revision = sim.revision;
    uint32_t link_id = sim.link_id;
    if (sim.state != DL_BLE_OFF) {
        memcpy(sim_bonds, sim.bonds, sizeof(sim_bonds));
        sim_bond_count = sim.bond_count;
    }
    memset(&sim, 0, sizeof(sim));
    sim_note(reason);
    sim.revision = revision + 1;
    sim.link_id = link_id;
    dl_radio_release(DL_RADIO_BLE);
}
static void sim_check_station(void)
{
    if (sim.wifi_paired && paired_station_lost())
        sim_power_off(N_("Wi-Fi changed / Bluetooth ended"));
}
void dl_ble_snapshot(dl_ble_view_t *out)
{
    sim_check_station();
    *out = sim;
}
dl_ble_state_t dl_ble_glance(void)
{
    sim_check_station();
    return sim.state;
}
bool dl_ble_active(void) { return dl_ble_glance() != DL_BLE_OFF; }
void dl_ble_set_battery(int percent) { (void)percent; }
static bool sim_submit(const dl_ble_request_t *r)
{
    sim_check_station();
    if (sim.state == DL_BLE_FAULT || r->length > BLE_VALUE_MAX ||
        (link_action(r->action) && !link_matches(r, &sim))) return false;
    if (r->action == DL_BT_OFF || (sim.wifi_paired && r->action == DL_BT_DISCONNECT)) {
        sim_power_off(N_("Bluetooth off"));
        return true;
    }
    ++sim.revision;
    if (sim.wifi_paired && !paired_action_allowed(r->action)) {
        sim_note(N_("Paired BLE is read-only"));
        return true;
    }
    if (sim.state == DL_BLE_OFF) {
        bool paired = r->action == DL_BT_PAIRED_WITH_WIFI;
        if (paired && !sim_bond_count) {
            sim_note(N_("Pair a device with Wi-Fi off first"));
            return true;
        }
        if (!(paired ? claim_paired_radio() : dl_radio_claim(DL_RADIO_BLE))) {
            sim_note(paired ? N_("Join a Wi-Fi network first") : N_("Turn Wi-Fi off to use Bluetooth"));
            return true;
        }
        sim.wifi_paired = paired;
        sim.state = DL_BLE_READY;
        sim.self = (dl_ble_addr_t){.bytes = {0x12, 0xAB, 0x44, 0x27, 0x6F, 0x34}};
        snprintf(sim.name, sizeof(sim.name), "Daylight-AB12");
        memcpy(sim.bonds, sim_bonds, sizeof(sim.bonds));
        sim.bond_count = sim_bond_count;
        sim_note(paired ? N_("Wi-Fi stays connected") : N_("Bluetooth ready"));
    }
    bool linked = sim.state == DL_BLE_CONNECTED;
    switch (r->action) {
    case DL_BT_SCAN_ACTIVE:
    case DL_BT_SCAN_PASSIVE:
        if (linked) { sim_note(N_("Disconnect before scanning")); break; }
        sim.state = DL_BLE_READY;
        sim.visible = false;
        sim.near_count = 0;
        sim_peer("Desk lamp", 0x01, -48, true, BLE_NO_MAKER);
        sim_peer("Heart strap", 0x02, -63, true, 0x0087);
        sim_peer("Bike computer", 0x03, -71, true, BLE_NO_MAKER);
        sim_peer("", 0x04, -80, false, 0x004C);
        sim_note(N_("Tap a device to connect"));
        break;
    case DL_BT_CONNECT: {
        bool bonded = false;
        for (unsigned i = 0; i < sim.bond_count; ++i)
            if (!memcmp(&sim.bonds[i], &r->addr, sizeof(r->addr))) bonded = true;
        if (sim.wifi_paired && !bonded) {
            sim_note(N_("Pair a device with Wi-Fi off first"));
            break;
        }
        sim_unlink();
        sim.state = DL_BLE_CONNECTED;
        sim.visible = false;
        sim.peer = r->addr;
        ++sim.link_id;
        sim.mtu = 185;
        sim_service(1, 7, "0x1800");
        sim_service(8, 12, "0x180f");
        sim_service(13, 22, "0x181a");
        sim.encrypted = sim.bonded = bonded;
        sim_note(N_("Choose a service"));
        break;
    }
    case DL_BT_DISCONNECT:
        if (!linked) break;
        sim_unlink();
        sim.state = sim.visible ? DL_BLE_ADVERTISING : DL_BLE_READY;
        sim_note(N_("Disconnected"));
        break;
    case DL_BT_SERVICES:
        sim.chr_count = 0;
        sim.service_start = 0;
        sim_note(N_("Choose a service"));
        break;
    case DL_BT_CHARS:
        if (!linked) break;
        sim.chr_count = 0;
        sim.service_start = r->handle;
        if (r->handle == 1) sim_char(3, DL_BLE_READ | DL_BLE_WRITE, "0x2a00");
        if (r->handle == 8) sim_char(10, DL_BLE_READ | DL_BLE_NOTIFY, "0x2a19");
        if (r->handle == 13) {
            sim_char(15, DL_BLE_READ | DL_BLE_NOTIFY, "0x2a6e");
            sim_char(18, DL_BLE_READ, "0x2a6f");
            sim_char(21, DL_BLE_WRITE_NR, "6e400002-b5a3-f393-e0a9-e50e24dcca9e");
        }
        sim_note(N_("Choose a value"));
        break;
    case DL_BT_READ:
        if (!linked) break;
        if (r->handle == 3) sim_value(3, "Desk lamp", 9);
        else if (r->handle == 10) sim_value(10, (const uint8_t[]){87}, 1);
        else if (r->handle == 15) sim_value(15, (const uint8_t[]){0x2A, 0x09}, 2);
        else sim_value(r->handle, (const uint8_t[]){0x94, 0x11}, 2);
        sim_note(N_("Value read"));
        break;
    case DL_BT_WRITE:
        if (!linked) break;
        sim_value(r->handle, r->value, r->length);
        sim_note(N_("Value written"));
        break;
    case DL_BT_SUBSCRIBE:
    case DL_BT_UNSUBSCRIBE:
        for (unsigned i = 0; i < sim.chr_count; ++i)
            if (sim.chars[i].handle == r->handle) sim.chars[i].subscribed = r->action == DL_BT_SUBSCRIBE;
        if (r->action == DL_BT_SUBSCRIBE) {
            sim_value(r->handle, (const uint8_t[]){86}, 1);
            ++sim.received;
        }
        sim_note(r->action == DL_BT_SUBSCRIBE ? N_("Live updates on") : N_("Live updates off"));
        break;
    case DL_BT_PAIR:
        if (!linked) break;
        sim.pairing = DL_PAIR_COMPARE;
        sim.passkey = 482913;
        sim_note(N_("Check that both codes match"));
        break;
    case DL_BT_APPROVE:
        if (sim.pairing == DL_PAIR_NONE) break;
        sim.pairing = DL_PAIR_NONE;
        sim.encrypted = sim.bonded = true;
        if (sim.bond_count < BLE_BOND_MAX) sim.bonds[sim.bond_count++] = sim.peer;
        sim_note(N_("Paired / link encrypted"));
        break;
    case DL_BT_REJECT:
        sim.pairing = DL_PAIR_NONE;
        sim_note(N_("Pairing canceled"));
        break;
    case DL_BT_FORGET:
        for (unsigned i = 0; i < sim.bond_count; ++i)
            if (!memcmp(&sim.bonds[i], &r->addr, sizeof(r->addr))) {
                memmove(&sim.bonds[i], &sim.bonds[i + 1], (sim.bond_count - i - 1) * sizeof(sim.bonds[0]));
                memset(&sim.bonds[--sim.bond_count], 0, sizeof(sim.bonds[0]));
                break;
            }
        sim_note(N_("Pairing removed"));
        break;
    case DL_BT_ADVERTISE:
        if (linked) { sim_note(N_("Disconnect the current device first")); break; }
        sim.state = DL_BLE_ADVERTISING;
        sim.visible = true;
        snprintf(sim.notice, sizeof(sim.notice), tr("Phones can connect to %.20s"), "Daylight-AB12");
        break;
    case DL_BT_STOP_ADV:
        if (sim.state == DL_BLE_ADVERTISING) sim.state = DL_BLE_READY;
        sim.visible = false;
        sim_note(N_("Hidden from phones"));
        break;
    case DL_BT_SEND:
        ++sim.echo_notifies;
        sim_note(N_("Message sent"));
        break;
    default:
        break;
    }
    return true;
}
bool dl_ble_submit(const dl_ble_request_t *r)
{
    bool accepted = sim_submit(r);
    if (accepted) events_post(EVENT_BLUETOOTH);
    return accepted;
}
bool dl_ble_sim_phone(void)
{
    if (sim.state != DL_BLE_ADVERTISING) return false;
    sim_unlink();
    ++sim.link_id;
    ++sim.revision;
    sim.state = DL_BLE_CONNECTED;
    sim.peripheral = sim.listening = true;
    sim_note(N_("A device connected"));
    events_post(EVENT_BLUETOOTH);
    return true;
}
bool ble_devicecheck(char *message, size_t capacity)
{
    snprintf(message, capacity, "The radio check needs the CoreS3");
    return false;
}
#endif

/* "ble ..." on the USB console drives the same requests as the touch app, so
   a computer can test both ends of a link. */
void ble_console(const char *arguments, char *out, size_t capacity)
{
    char verb[12] = "", rest[40] = "";
    int index = -1;
    sscanf(arguments, "%11s %39[^\n]", verb, rest);
    if (isdigit((unsigned char)rest[0])) index = atoi(rest);
    const char *payload = strchr(rest, ' ');
    payload = payload ? payload + 1 : "";
    dl_ble_view_t v;
    dl_ble_snapshot(&v);
    dl_ble_request_t r = {.link_id = v.link_id};
    bool send = true;
    static const struct { const char *verb; dl_ble_action_t action; } plain[] = {
        {"on", DL_BT_ON},         {"off", DL_BT_OFF},          {"scan", DL_BT_SCAN_ACTIVE},
        {"alongside", DL_BT_PAIRED_WITH_WIFI},
        {"listen", DL_BT_SCAN_PASSIVE}, {"stop", DL_BT_STOP_SCAN}, {"show", DL_BT_ADVERTISE},
        {"hide", DL_BT_STOP_ADV}, {"drop", DL_BT_DISCONNECT},  {"services", DL_BT_SERVICES},
        {"pair", DL_BT_PAIR},     {"yes", DL_BT_APPROVE},      {"no", DL_BT_REJECT},
    };
    bool matched = false;
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); ++i)
        if (!strcmp(verb, plain[i].verb)) {
            r.action = plain[i].action;
            matched = true;
        }
    size_t used = 0;
    if (matched) {
    } else if (!strcmp(verb, "heap")) {
#if defined(ESP_PLATFORM) && defined(CONFIG_BT_NIMBLE_ENABLED)
        dl_radio_heap_t heap = radio_heap();
        snprintf(out, capacity, "internal=%zu largest=%zu dma_largest=%zu admission=%d ready=%d",
                 heap.internal_free, heap.internal_block, heap.dma_block, dl_radio_heap_for_start(heap),
                 dl_radio_paired_available());
#else
        snprintf(out, capacity, "Heap reading needs the CoreS3");
#endif
        return;
    } else if (!strcmp(verb, "bond") && index >= 0 && index < v.bond_count) {
        r.action = DL_BT_CONNECT;
        r.addr = v.bonds[index];
    } else if (!strcmp(verb, "connect") && index >= 0 && index < v.near_count) {
        r.action = DL_BT_CONNECT;
        r.addr = v.near[index].addr;
    } else if (!strcmp(verb, "open") && index >= 0 && index < v.svc_count) {
        r.action = DL_BT_CHARS;
        r.handle = v.services[index].start;
    } else if ((!strcmp(verb, "read") || !strcmp(verb, "watch") || !strcmp(verb, "unwatch") ||
                !strcmp(verb, "write")) && index >= 0 && index < v.chr_count) {
        r.action = verb[0] == 'r' ? DL_BT_READ : verb[0] == 'u' ? DL_BT_UNSUBSCRIBE
                   : verb[1] == 'a' ? DL_BT_SUBSCRIBE : DL_BT_WRITE;
        r.handle = v.chars[index].handle;
        if (r.action == DL_BT_WRITE) {
            int length = dl_ble_parse_value(payload, r.value, sizeof(r.value));
            if (length < 0) send = false;
            else r.length = (uint8_t)length;
        }
    } else if (!strcmp(verb, "send")) {
        int length = dl_ble_parse_value(rest, r.value, sizeof(r.value));
        r.action = DL_BT_SEND;
        if (length < 0) send = false;
        else r.length = (uint8_t)length;
    } else if (!strcmp(verb, "code") && index >= 0) {
        r.action = DL_BT_APPROVE;
        r.passkey = (uint32_t)index;
    } else if (!strcmp(verb, "forget") && index >= 0 && index < v.bond_count) {
        r.action = DL_BT_FORGET;
        r.addr = v.bonds[index];
    } else if (!strcmp(verb, "near")) {
        used = (size_t)snprintf(out, capacity, "near=%u", v.near_count);
        for (unsigned i = 0; i < v.near_count && used + 64 < capacity; ++i) {
            char address[18];
            dl_ble_format_addr(v.near[i].addr, address);
            used += (size_t)snprintf(out + used, capacity - used, " | %u %s %d %c %s", i, address, v.near[i].rssi,
                                     v.near[i].connectable ? 'c' : '-', v.near[i].name[0] ? v.near[i].name : "-");
        }
        return;
    } else if (!strcmp(verb, "tree")) {
        used = (size_t)snprintf(out, capacity, "services=%u values=%u", v.svc_count, v.chr_count);
        for (unsigned i = 0; i < v.svc_count && used + 56 < capacity; ++i)
            used += (size_t)snprintf(out + used, capacity - used, " | s%u %s", i, v.services[i].uuid);
        for (unsigned i = 0; i < v.chr_count && used + 64 < capacity; ++i)
            used += (size_t)snprintf(out + used, capacity - used, " | v%u %s p=%02x%s", i, v.chars[i].uuid,
                                     v.chars[i].properties, v.chars[i].subscribed ? " live" : "");
        return;
    } else if (strcmp(verb, "status")) {
        snprintf(out, capacity, "unknown / on off alongside scan listen stop near connect N bond N services open N tree read N "
                                "write N TEXT watch N unwatch N pair yes no code N show hide send TEXT drop forget N heap status");
        return;
    } else
        send = false;
    if (strcmp(verb, "status")) {
        bool accepted = send && dl_ble_submit(&r);
        snprintf(out, capacity, "%s %s", accepted ? "accepted" : send ? "busy" : "invalid", verb);
        return;
    }
    char self[18], peer[18], value[72];
    dl_ble_format_addr(v.self, self);
    dl_ble_format_addr(v.peer, peer);
    dl_ble_format_value(v.value, v.value_len, value, sizeof(value));
    snprintf(out, capacity,
             "state=%d name=%s addr=%s near=%u link=%lu role=%s peer=%s secure=%d bonded=%d bonds=%u services=%u "
             "values=%u busy=%d pairing=%d code=%06lu listening=%d received=%lu echo=%lu/%lu/%lu handle=%u "
             "value=[%s] notice=[%s] shared=%d radio=%d",
             (int)v.state, v.name[0] ? v.name : "-", self, v.near_count, (unsigned long)v.link_id,
             v.state != DL_BLE_CONNECTED ? "-" : v.peripheral ? "peripheral" : "central", peer, v.encrypted,
             v.bonded, v.bond_count, v.svc_count, v.chr_count, v.busy, (int)v.pairing, (unsigned long)v.passkey,
             v.listening, (unsigned long)v.received, (unsigned long)v.echo_reads, (unsigned long)v.echo_writes,
             (unsigned long)v.echo_notifies, v.value_handle, value, v.notice, v.wifi_paired, dl_radio_owner());
}
