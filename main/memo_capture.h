#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    /* 0 keeps the left microphone, 256 keeps the right microphone. */
    unsigned right_weight;
    bool initialized;
} memo_mix_t;

typedef struct {
    uint8_t level; /* Meter scale, 0–100 over roughly −48 to 0 dBFS. */
    bool clipping;
} memo_meter_t;

/* Mix one capture block in place. A zero-initialized mixer starts on the left. */
memo_meter_t memo_capture_mix(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count);

/* Voice Notes keeps correlated inputs at a stable gain through brief overloads. */
memo_meter_t memo_recording_mix(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count);

/* Exercise both input orderings with synthetic PCM in RAM. */
bool memo_recording_selftest(void);
