#pragma once
#include <stdbool.h>
#include <stdint.h>

// The CST816S can return the same point until its next interrupt. Keep a new
// contact away from LVGL (including wake and rim buttons) until it repeats.
enum { PANEL_BAD = -1, PANEL_UP, PANEL_DOWN, PANEL_PENDING };
typedef struct {
    int state, x, y;
    uint32_t fresh_ms, pulse;
    bool missed;
} panel_filter_t;

static inline int panel_cancel(panel_filter_t *f)
{
    f->state = PANEL_UP;
    return PANEL_BAD;
}

static inline int panel_sample(panel_filter_t *f, uint32_t now, uint32_t pulse,
                               const uint8_t *point, int *x, int *y)
{
    // A stationary finger on this panel produces a pulse about every 15 ms.
    // Allow for missed frames, but cancel well before a stale hold can fire.
    enum { CONFIRM_MS = 12, STALE_MS = 96, START_RADIUS = 64 };
    uint32_t age = now - f->fresh_ms;
    if (!point) {
        if (f->state != PANEL_DOWN || f->missed || age >= STALE_MS) return panel_cancel(f);
        f->missed = true;
        *x = f->x;
        *y = f->y;
        return PANEL_DOWN;
    }
    f->missed = false;
    int px = ((point[1] & 15) << 8) | point[2];
    int py = ((point[3] & 15) << 8) | point[4];
    unsigned event = point[1] >> 6;
    if (point[0] > 1 || (point[0] && (event == 3 || px >= 360 || py >= 360)))
        return panel_cancel(f);
    if (!point[0] || event == 1) {
        f->state = PANEL_UP;
        return PANEL_UP;
    }

    if (f->state == PANEL_UP) {
        f->x = px;
        f->y = py;
        f->fresh_ms = now;
        f->pulse = pulse;
        f->state = PANEL_PENDING;
        return PANEL_PENDING;
    }
    int dx = px - f->x, dy = py - f->y;
    int travel = dx * dx + dy * dy;
    if (f->state == PANEL_PENDING) {
        if (age >= STALE_MS || travel > START_RADIUS * START_RADIUS) return panel_cancel(f);
        if (pulse == f->pulse || age < CONFIRM_MS) return PANEL_PENDING;
        // Send the original point first. The caller replays the second
        // point immediately so a short swipe doesn't turn into a tap.
        *x = f->x;
        *y = f->y;
        f->state = PANEL_DOWN;
    } else {
        if (pulse == f->pulse && age >= STALE_MS) return panel_cancel(f);
        // Reject a jump across half the glass in a single fast poll.
        if (age <= 24 && travel > 180 * 180) return panel_cancel(f);
        *x = px;
        *y = py;
    }
    if (pulse != f->pulse) {
        f->pulse = pulse;
        f->fresh_ms = now;
    }
    f->x = px;
    f->y = py;
    return PANEL_DOWN;
}
