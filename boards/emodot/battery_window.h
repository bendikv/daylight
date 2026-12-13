#pragma once
#include <stdbool.h>
#include <stdint.h>

// The stock 1.8.8 gauge samples the resistor divider at one second intervals.
// Ignore duplicate polls and discard old samples after a long suspend.
typedef struct {
    int samples[10], sum, count, pos, detached;
    uint32_t last;
} battery_window_t;

static inline int battery_sample(battery_window_t *s, uint32_t ms, int raw, bool usb)
{
    if (usb) s->detached = 0;
    if (raw <= 1600 || raw >= 3100) return -1;
    uint32_t elapsed = ms - s->last;
    if (elapsed >= 10000) *s = (battery_window_t){0};
    if (!s->count || elapsed >= 900) {
        s->last = ms;
        s->sum += raw - s->samples[s->pos];
        s->samples[s->pos] = raw;
        if (++s->pos == 10) s->pos = 0;
        if (s->count < 10) ++s->count;
        if (!usb && s->detached < 10) ++s->detached;
    }
    return (s->sum + s->count/2) / s->count;
}

// Use the board maker's reference points. Readings below the window
// indicate low voltage, not a measured zero remaining capacity.
static inline int battery_estimate(int raw)
{
    if (raw < 0) return -1;
    if (raw >= 2450) return 100;
    return raw <= 2150 ? 0 : (raw-2150)/3;
}
