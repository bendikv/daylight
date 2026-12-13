#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WF_ROWS = 12, WF_PROFILES = 4 };
typedef enum {
    WF_OFF,
    WF_IDLE,
    WF_SCAN,
    WF_JOINING,
    WF_DHCP,
    WF_READY,
    WF_RETRY,
    WF_AP,
    WF_FAULT
} wf_state_t;
typedef enum { WF_OPEN, WF_WPA2, WF_WPA3, WF_UNSUPPORTED } wf_auth_t;
typedef struct {
    char ssid[33];
    wf_auth_t auth;
    int8_t rssi;
    uint8_t channel;
} wf_network_t;
typedef struct {
    bool fixed;
    char address[16], mask[16], gateway[16], dns[16];
} wf_address_t;
typedef enum {
    WF_ENABLE,
    WF_DISABLE,
    WF_NEARBY,
    WF_CONNECT,
    WF_USE_PROFILE,
    WF_DISCONNECT,
    WF_FORGET,
    WF_ADDRESS,
    WF_RECONNECT,
    WF_START_AP,
    WF_PROBE,
    WF_LOAD,
    WF_PHONE_AP,
    WF_RESUME
} wf_job_t;
typedef struct {
    wf_job_t type;
    wf_network_t network;
    char password[65];
    bool remember;
    uint8_t index;
    wf_address_t ip;
} wf_request_t;
typedef struct {
    uint32_t revision;
    wf_state_t state;
    /* rejoin: the device was on a saved network and returns to one at start. */
    bool retry, rejoin;
    uint8_t count, profiles, probe_count;
    int8_t probe; /* 0 untested, 1 running, 2 completed, -1 failed */
    wf_network_t rows[WF_ROWS], saved[WF_PROFILES], connected;
    wf_address_t settings;
    char notice[64], ip[16], gateway[16], dns[16];
    char ap_name[24], ap_password[17];
} wf_view_t;
void wf_read(wf_view_t *result);
#ifndef ESP_PLATFORM
void wf_simulate_view(const wf_view_t *view);
#endif
/* The state and the joined network's signal alone, for the status line. */
void wf_glance(wf_state_t *state, int8_t *rssi);
void wf_load_profiles(void);
/* At start: when the device was last on a saved network, switch the radio on
   and go back to it, or to the strongest other saved network in range. */
void wf_resume(void);
/* Which saved network to join after a scan, or -1. previous is the index of
   the one used last (or -1): it is kept unless it is out of range, or barely
   in range while another saved network is clearly stronger. */
int wf_choose(const wf_network_t *known, unsigned known_count, int previous,
              const wf_network_t *seen, unsigned seen_count);
bool wf_check_claim(void);
#if defined(ESP_PLATFORM) && defined(CONFIG_DAYLIGHT_EMODOT)
bool wf_game_claim(bool *started);
void wf_game_release(bool started);
#endif
bool wf_check_radio(bool enable);
bool wf_check_phone_ap(void);
void wf_phone_password(char out[9], uint32_t value);
void wf_check_release(void);
bool wf_submit(const wf_request_t *request);
bool wf_valid_address(const wf_address_t *address);
bool wf_valid_network(const wf_network_t *network, const char *password);
const char *wf_state_name(wf_state_t state);
const char *wf_auth_name(wf_auth_t type);
void wf_wipe(void *buffer, size_t length);
