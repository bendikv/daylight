#pragma once
#include "arcade_game.h"

// A snapshot, never a delta. Both S3s run the same little-endian format.
// Discovery is scoped to a game. A fresh random ID belongs to just one match.
enum { VS_NAME_BYTES=24 };
enum { VS_FIND, VS_PAIRED, VS_READY, VS_COUNT, VS_PLAY, VS_FINISH, VS_QUIT };
enum { VS_HOLD=1, VS_ACK=2, VS_FIXED=4 };
typedef struct {
    uint32_t magic, from, to, seq;
    uint8_t slot, phase, flags, finish;
    uint32_t ms, score, data[8];
    uint8_t look[8];
} vs_frame_t;
typedef struct {
    vs_frame_t me, other;
    char local_name[VS_NAME_BYTES+1], peer_name[VS_NAME_BYTES+1];
    uint32_t opened, seen, countdown, finish_seen;
    uint32_t heard, confirmed; // time of passive discovery and two-way reply
    bool nearby;
    uint32_t visit_key; // local only, zero for games and first meetings
    bool lost, agreed;
} vs_link_t;
bool vs_supported(int slot);
unsigned vs_limit(int slot);
void vs_init(vs_link_t *v, int slot, uint32_t id, uint32_t now);
void vs_set_name(vs_link_t *link,const char *name);
vs_frame_t vs_packet(const vs_link_t *link);
bool vs_accept(vs_link_t *v, const vs_frame_t *in, uint32_t now);
bool vs_left(const vs_link_t *v);
uint32_t vs_seed(const vs_link_t *v);
bool vs_hold(const vs_link_t *v,uint32_t now);
void vs_step(vs_link_t *v,uint32_t now);
int vs_result(const vs_link_t *v);  // +1 win, -1 loss, 0 tie
bool vs_transport_begin(void);
bool vs_transport_poll(vs_link_t *v,uint32_t now);
void vs_transport_end(vs_link_t *v);
#ifndef ESP_PLATFORM
void vs_simulate_peer(bool on);
#endif
