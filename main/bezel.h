#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BEZEL_NONE, BEZEL_BACK, BEZEL_HOME, BEZEL_SWITCH, BEZEL_QUIETER, BEZEL_LOUDER,
    BEZEL_VOICE, BEZEL_VOICE_END, BEZEL_VOICE_CANCEL, BEZEL_CONTROLS
} bezel_action_t;

typedef struct {
    uint32_t last_repeat;
    int16_t x, y;
    uint8_t id;
    bezel_action_t zone;
    bool repeated;
} bezel_t;

bool bezel_begin(bezel_t *key, unsigned id, int x, int y, uint32_t now);
bool bezel_matches(const bezel_t *key, unsigned id, int x, int y);
bezel_action_t bezel_hold(bezel_t *key, uint32_t now);
bezel_action_t bezel_release(bezel_t *key);
bezel_action_t bezel_cancel(bezel_t *key);

#ifdef __cplusplus
}
#endif
