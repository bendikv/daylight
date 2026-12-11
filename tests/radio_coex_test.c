#include "radio_coex.h"
#include <assert.h>

static void station_event_order(void)
{
    dl_radio_policy_t policy = {0};
    dl_wifi_station_events_t events = {0};
    assert(dl_radio_policy_claim(&policy, DL_RADIO_WIFI));
    uint32_t previous = policy.station_epoch;
    dl_wifi_got_ip(&events, 1, previous);
    assert(!dl_wifi_ip_matches(events, 1, previous)); /* Old lease with no link. */
    dl_wifi_link(&events, true);
    dl_wifi_got_ip(&events, 1, previous);
    dl_wifi_station_events_t queued = events;
    assert(dl_wifi_ip_matches(queued, 1, previous));
    assert(!dl_wifi_ip_matches(queued, 0, previous)); /* Link alone never proves IP. */
    assert(!dl_wifi_ip_matches(queued, 2, previous)); /* Different live lease. */
    dl_radio_policy_station_lost(&policy);
    dl_wifi_link(&events, false);
    assert(!dl_wifi_ip_matches(queued, 1, policy.station_epoch));
    assert(!dl_radio_policy_station_joined(&policy, queued.epoch));
    dl_wifi_link(&events, true);
    assert(!dl_wifi_ip_matches(events, 1, policy.station_epoch));
    dl_wifi_got_ip(&events, 1, policy.station_epoch); /* Same address on the new link. */
    assert(dl_wifi_ip_matches(events, 1, policy.station_epoch));
}

static void fault_and_gatt(void)
{
    assert(dl_radio_stop_state(false, false, false, false) == DL_STOP_FAULT);
    assert(dl_radio_stop_state(true, false, false, false) == DL_STOP_PENDING);
    assert(dl_radio_stop_state(true, false, false, true) == DL_STOP_FAULT);
    assert(dl_radio_stop_state(true, true, false, false) == DL_STOP_FAULT);
    assert(dl_radio_stop_state(true, true, true, false) == DL_STOP_COMPLETE);

    bool busy = false;
    assert(dl_radio_gatt_reserve(&busy, true) && busy);
    assert(!dl_radio_gatt_reserve(&busy, false));
    assert(!dl_radio_gatt_same_link(7, 2, 6, 2)); /* Reused handle, replacement link. */
    assert(!dl_radio_gatt_same_link(7, 2, 7, 3));
    if (dl_radio_gatt_same_link(7, 2, 7, 2)) busy = false; /* Callback before caller returns. */
    assert(!busy && dl_radio_gatt_reserve(&busy, false) && !busy);
}

int main(void)
{
    station_event_order();
    fault_and_gatt();
    dl_radio_policy_t radio = {0};
    assert(!dl_radio_policy_claim(&radio, DL_RADIO_SHARED));
    dl_radio_policy_station_joined(&radio, radio.station_epoch);
    assert(!dl_radio_policy_claim_paired(&radio));
    assert(dl_radio_policy_claim(&radio, DL_RADIO_BLE));
    assert(!dl_radio_policy_claim(&radio, DL_RADIO_WIFI));
    dl_radio_policy_release(&radio, DL_RADIO_BLE);

    assert(dl_radio_policy_claim(&radio, DL_RADIO_WIFI));
    assert(!dl_radio_policy_claim_paired(&radio)); /* Scanning, joining or hotspot. */
    assert(!dl_radio_policy_claim(&radio, DL_RADIO_BLE));
    dl_radio_policy_station_joined(&radio, radio.station_epoch);
    assert(!dl_radio_policy_claim(&radio, DL_RADIO_BLE)); /* Normal startup stays exclusive. */
    assert(dl_radio_policy_claim_paired(&radio));
    assert(radio.owners == DL_RADIO_SHARED && radio.paired && !radio.station_lost);
    assert(!dl_radio_policy_claim_paired(&radio));

    uint32_t epoch = radio.station_epoch;
    dl_radio_policy_station_lost(&radio);
    dl_radio_policy_station_joined(&radio, epoch);
    assert(!radio.station_ready);
    dl_radio_policy_station_joined(&radio, radio.station_epoch);
    assert(radio.station_lost); /* Rejoin never revives the old session. */
    assert(radio.owners == DL_RADIO_SHARED);
    dl_radio_policy_release(&radio, DL_RADIO_WIFI);
    assert(radio.owners == DL_RADIO_BLE && radio.station_lost);
    assert(!dl_radio_policy_claim(&radio, DL_RADIO_WIFI)); /* Teardown must finish first. */
    dl_radio_policy_release(&radio, DL_RADIO_BLE);
    assert(radio.owners == DL_RADIO_FREE && !radio.paired && !radio.station_lost);
    assert(dl_radio_policy_claim(&radio, DL_RADIO_WIFI));
    dl_radio_policy_station_joined(&radio, radio.station_epoch);
    assert(dl_radio_policy_claim_paired(&radio));
    dl_radio_policy_release(&radio, DL_RADIO_BLE);
    assert(radio.owners == DL_RADIO_WIFI && dl_radio_policy_available(&radio));

    assert(dl_radio_heap_for_start((dl_radio_heap_t){65536, 12288, 8192}));
    assert(!dl_radio_heap_for_start((dl_radio_heap_t){65535, 12288, 8192}));
    assert(!dl_radio_heap_for_start((dl_radio_heap_t){65536, 12287, 8192}));
    assert(!dl_radio_heap_for_start((dl_radio_heap_t){65536, 12288, 8191}));
    assert(dl_radio_heap_for_run((dl_radio_heap_t){24576, 6144, 4096}, false));
    assert(!dl_radio_heap_for_run((dl_radio_heap_t){24575, 6144, 4096}, false));
    assert(!dl_radio_heap_for_run((dl_radio_heap_t){24576, 6143, 4096}, false));
    assert(!dl_radio_heap_for_run((dl_radio_heap_t){24576, 6144, 4095}, false));
    assert(!dl_radio_heap_for_run((dl_radio_heap_t){24576, 6144, 4096}, true));
    assert(dl_radio_heap_for_run((dl_radio_heap_t){32768, 6144, 4096}, true));
    assert(dl_radio_interval_ok(80, 160));
    assert(!dl_radio_interval_ok(79, 160) && !dl_radio_interval_ok(80, 161));
    assert(!dl_radio_interval_ok(120, 100));
}
