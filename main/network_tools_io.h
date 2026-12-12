#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "files_store.h"
typedef enum { NET_CHECK, NET_COMPARE, NET_APPLY } net_job_t;
typedef struct {
    uint32_t revision, station_epoch, sample_ms;
    bool busy, compared;
    char link[28], ip[16], gateway[16], dns[36], https[88], clock[128];
    int64_t delta;
    uint32_t rtt;
} net_result_t;
typedef struct {
    uint32_t revision;
    bool active, working, receive, completed, remote_peer, page_opened;
    uint32_t bytes, crc;
    char code[9], status[128];
    unsigned left;
    uint32_t internal_free, dma_block, http_stack;
} transfer_result_t;
bool net_run(net_job_t type, const char *hostname, int offset);
void net_read(net_result_t *result);
#ifndef ESP_PLATFORM
void net_simulate_result(const net_result_t *result);
void transfer_simulate_result(const transfer_result_t *result);
#endif
bool net_host_valid(const char *hostname);
bool net_clock_packet(const uint8_t *data, size_t n, const uint8_t cookie[8], int64_t *unix_us);
void net_close(void);
void net_clear_results(void);
bool transfer_start(bool receive, unsigned volume, uint32_t generation, const char *relative);
enum { PHONE_PHASE_SECONDS = 600, PHONE_TEST_BYTES = 1537 };
#ifdef ESP_PLATFORM
/* Restricted to an internal test directory created by the caller for this run. */
bool transfer_phone_start(bool receive, const char *folder, uint32_t session);
#endif
void transfer_read(transfer_result_t *result);
void transfer_end(void);
bool transfer_selftest(void);
