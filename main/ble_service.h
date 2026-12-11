#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "radio_coex.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bluetooth Low Energy for the CoreS3: scanning, one connection in either
   role, a GATT client for the peer's services, pairing with stored bonds and
   a small GATT server for phones. Wi-Fi and BLE are exclusive by default.
   The paired reader optionally shares the radio with a Wi-Fi station. */

enum { BLE_NEAR_MAX = 12, BLE_SVC_MAX = 12, BLE_CHR_MAX = 18, BLE_BOND_MAX = 4, BLE_VALUE_MAX = 64 };
enum { BLE_NO_MAKER = 0xFFFF };

typedef enum {
    DL_BLE_OFF, DL_BLE_STARTING, DL_BLE_READY, DL_BLE_SCANNING, DL_BLE_CONNECTING,
    DL_BLE_CONNECTED, DL_BLE_ADVERTISING, DL_BLE_STOPPING, DL_BLE_FAULT
} dl_ble_state_t;

/* type: 0 public, 1 random. bytes are least significant first, as on air. */
typedef struct { uint8_t type, bytes[6]; } dl_ble_addr_t;
typedef struct {
    dl_ble_addr_t addr;
    char name[32];
    int8_t rssi;
    bool connectable;
    uint16_t maker; /* Bluetooth company identifier, or BLE_NO_MAKER */
} dl_ble_peer_t;
typedef struct { uint16_t start, end; char uuid[37]; } dl_ble_svc_t;
typedef struct { uint16_t handle; uint8_t properties; bool subscribed; char uuid[37]; } dl_ble_chr_t;
enum { DL_BLE_READ = 2, DL_BLE_WRITE_NR = 4, DL_BLE_WRITE = 8, DL_BLE_NOTIFY = 16, DL_BLE_INDICATE = 32 };
typedef enum { DL_PAIR_NONE, DL_PAIR_COMPARE, DL_PAIR_DISPLAY, DL_PAIR_INPUT } dl_pair_kind_t;

typedef struct {
    uint32_t revision, link_id;
    dl_ble_state_t state;
    /* visible: advertising is wanted. listening: the phone subscribed to messages. */
    bool peripheral, busy, encrypted, bonded, visible, listening, more_services, more_chars, wifi_paired;
    uint8_t near_count, svc_count, chr_count, bond_count;
    dl_ble_addr_t self, peer, bonds[BLE_BOND_MAX];
    dl_ble_peer_t near[BLE_NEAR_MAX];
    dl_ble_svc_t services[BLE_SVC_MAX];
    dl_ble_chr_t chars[BLE_CHR_MAX];
    uint16_t service_start, value_handle, mtu;
    uint8_t value[BLE_VALUE_MAX], value_len;
    bool value_truncated;
    dl_pair_kind_t pairing;
    uint32_t passkey;
    uint32_t received, echo_reads, echo_writes, echo_notifies;
    char name[20], notice[64];
} dl_ble_view_t;

typedef enum {
    DL_BT_ON, DL_BT_OFF, DL_BT_SCAN_ACTIVE, DL_BT_SCAN_PASSIVE, DL_BT_STOP_SCAN, DL_BT_CONNECT,
    DL_BT_DISCONNECT, DL_BT_SERVICES, DL_BT_CHARS, DL_BT_READ, DL_BT_WRITE, DL_BT_SUBSCRIBE,
    DL_BT_UNSUBSCRIBE, DL_BT_PAIR, DL_BT_APPROVE, DL_BT_REJECT, DL_BT_FORGET, DL_BT_ADVERTISE,
    DL_BT_STOP_ADV, DL_BT_SEND, DL_BT_PAIRED_WITH_WIFI
} dl_ble_action_t;

/* Link actions carry the link_id from the snapshot that produced the request.
   handle is a service start handle for DL_BT_CHARS and a characteristic value
   handle for read, write and subscribe. DL_BT_SEND updates the Daylight
   message characteristic and notifies the subscribed phone on that link. */
typedef struct {
    dl_ble_action_t action;
    dl_ble_addr_t addr;
    uint16_t handle;
    uint8_t value[BLE_VALUE_MAX], length;
    uint32_t passkey, link_id;
} dl_ble_request_t;

/* Wi-Fi and Bluetooth share one radio and the same scarce internal RAM. */
bool dl_radio_claim(dl_radio_t owner);
void dl_radio_release(dl_radio_t owner);
dl_radio_t dl_radio_owner(void);
uint32_t dl_radio_station_epoch(void);
void dl_radio_station_lost(void);
bool dl_radio_station_joined(uint32_t epoch);
bool dl_radio_paired_available(void);

void dl_ble_snapshot(dl_ble_view_t *out);
/* The state alone, for the status line. */
dl_ble_state_t dl_ble_glance(void);
bool dl_ble_submit(const dl_ble_request_t *request);
/* True from the moment Bluetooth starts until it is fully off. */
bool dl_ble_active(void);
/* Battery percentage for the standard Battery Service; negative when unknown. */
void dl_ble_set_battery(int percent);
#ifndef ESP_PLATFORM
/* A scripted phone connects to the desktop simulator's advertised service. */
bool dl_ble_sim_phone(void);
void dl_ble_sim_fail_stop(void);
#endif

void dl_ble_format_addr(dl_ble_addr_t addr, char out[18]);
const char *dl_ble_state_name(dl_ble_state_t state);
/* Names for common 16-bit services and characteristics; NULL when unknown. */
const char *dl_ble_uuid_name(const char *uuid);
const char *dl_ble_maker_name(uint16_t maker);
/* Printable text when every byte is printable, otherwise spaced hex. */
void dl_ble_format_value(const uint8_t *value, size_t length, char *out, size_t capacity);
/* An advertised name as the pixel fonts can show it: it ends at the first zero
   byte, and a character the fonts cannot draw becomes '?' (pixel_font.h). */
void dl_ble_clean_name(const uint8_t *raw, size_t length, char *out, size_t capacity);
/* "0x2A" style hex or plain text to bytes. Returns the length, or -1. */
int dl_ble_parse_value(const char *text, uint8_t *out, size_t capacity);

bool ble_selftest(char *message, size_t capacity);
/* Powers the radio, scans, advertises and powers it off again. */
bool ble_devicecheck(char *message, size_t capacity);
/* USB console: "on", "scan", "list", "connect 0", "read 2", ... */
void ble_console(const char *arguments, char *out, size_t capacity);

#define DAYLIGHT_BLE_SERVICE_UUID "a8ff0001-6bb5-4ab4-bc17-8921e0745dc3"
#define DAYLIGHT_BLE_ECHO_UUID    "a8ff0002-6bb5-4ab4-bc17-8921e0745dc3"
#define DAYLIGHT_BLE_SECURE_UUID  "a8ff0003-6bb5-4ab4-bc17-8921e0745dc3"

#ifdef __cplusplus
}
#endif
