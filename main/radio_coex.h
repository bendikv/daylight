#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { DL_RADIO_FREE = 0, DL_RADIO_WIFI = 1, DL_RADIO_BLE = 2,
               DL_RADIO_SHARED = DL_RADIO_WIFI | DL_RADIO_BLE } dl_radio_t;

typedef struct {
    dl_radio_t owners;
    uint32_t station_epoch;
    bool station_ready, paired, station_lost;
} dl_radio_policy_t;

typedef struct {
    size_t internal_free, internal_block, dma_block;
} dl_radio_heap_t;

static inline bool dl_radio_policy_claim(dl_radio_policy_t *radio, dl_radio_t owner)
{
    if (owner != DL_RADIO_WIFI && owner != DL_RADIO_BLE) return false;
    if (radio->owners != DL_RADIO_FREE && radio->owners != owner) return false;
    if (radio->paired) return false;
    radio->owners = owner;
    return true;
}

static inline void dl_radio_policy_station_lost(dl_radio_policy_t *radio)
{
    ++radio->station_epoch;
    radio->station_ready = false;
    if (radio->paired) radio->station_lost = true;
}

static inline bool dl_radio_policy_station_joined(dl_radio_policy_t *radio, uint32_t epoch)
{
    if (radio->station_epoch != epoch || !(radio->owners & DL_RADIO_WIFI)) return false;
    radio->station_ready = true;
    return true;
}

/* Lease evidence belongs to its association and the radio epoch at receipt. */
typedef struct { uint32_t address, epoch; bool linked; } dl_wifi_station_events_t;

static inline void dl_wifi_link(dl_wifi_station_events_t *events, bool attached)
{
    *events = (dl_wifi_station_events_t){.linked = attached};
}

static inline void dl_wifi_got_ip(dl_wifi_station_events_t *events, uint32_t address, uint32_t epoch)
{
    if (!events->linked) return;
    events->address = address;
    events->epoch = epoch;
}

static inline bool dl_wifi_ip_matches(dl_wifi_station_events_t events, uint32_t live_address, uint32_t epoch)
{
    return events.linked && events.address && events.address == live_address && events.epoch == epoch;
}

static inline void dl_radio_policy_release(dl_radio_policy_t *radio, dl_radio_t owner)
{
    if (owner == DL_RADIO_WIFI) dl_radio_policy_station_lost(radio);
    else if (owner == DL_RADIO_BLE) radio->paired = radio->station_lost = false;
    else return;
    radio->owners = (dl_radio_t)(radio->owners & ~owner);
}

static inline bool dl_radio_policy_available(const dl_radio_policy_t *radio)
{
    return radio->owners == DL_RADIO_WIFI && radio->station_ready;
}

static inline bool dl_radio_policy_claim_paired(dl_radio_policy_t *radio)
{
    if (!dl_radio_policy_available(radio)) return false;
    radio->paired = true;
    radio->owners = DL_RADIO_SHARED;
    return true;
}

typedef enum { DL_STOP_PENDING, DL_STOP_COMPLETE, DL_STOP_FAULT } dl_radio_stop_t;

static inline dl_radio_stop_t dl_radio_stop_state(bool task_started, bool sdk_finished,
                                                  bool sdk_success, bool expired)
{
    if (!task_started || (sdk_finished && !sdk_success) || (!sdk_finished && expired))
        return DL_STOP_FAULT;
    return sdk_finished ? DL_STOP_COMPLETE : DL_STOP_PENDING;
}

static inline bool dl_radio_gatt_reserve(bool *busy, bool awaits_callback)
{
    if (*busy) return false;
    *busy = awaits_callback;
    return true;
}

static inline bool dl_radio_gatt_same_link(uint32_t current, uint16_t live, uint32_t tag, uint16_t handle)
{
    return current == tag && live == handle;
}

/* BLE consumed roughly 38 KiB of internal heap on the SE in the exclusive
   hardware check. Apply these floors after allocating the BLE worker stack.
   DMA memory is a subset of internal RAM, so look at the largest DMA block. */
static inline bool dl_radio_heap_for_start(dl_radio_heap_t heap)
{
    return heap.internal_free >= 64 * 1024 && heap.internal_block >= 12 * 1024 &&
           heap.dma_block >= 8 * 1024;
}

static inline bool dl_radio_heap_for_run(dl_radio_heap_t heap, bool updating)
{
    return heap.internal_free >= (updating ? 32 : 24) * 1024u &&
           heap.internal_block >= 6 * 1024 && heap.dma_block >= 4 * 1024;
}

/* Connection interval units are 1.25 ms. Never allow a peer to renegotiate a
   high-duty connection while Wi-Fi is sharing the radio. */
enum { DL_RADIO_CONN_MIN = 80, DL_RADIO_CONN_MAX = 160 };
static inline bool dl_radio_interval_ok(unsigned min, unsigned max)
{
    return min >= DL_RADIO_CONN_MIN && max <= DL_RADIO_CONN_MAX && min <= max;
}
