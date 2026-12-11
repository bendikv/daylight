#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    VOICE_SHORTCUT_BLOCK = 441, /* 20 ms at 22,050 Hz. */
    VOICE_SHORTCUT_FRAMES = 112,
    VOICE_PROFILE_MAX_FRAMES = 68,
    VOICE_SHORTCUT_COEFFICIENTS = 8,
    VOICE_SHORTCUT_EXAMPLES = 3,
    VOICE_SHORTCUT_ACTIONS = 4,
};

typedef struct {
    int8_t cepstrum[VOICE_SHORTCUT_COEFFICIENTS];
    uint16_t level;
} voice_shortcut_frame_t;

typedef struct {
    voice_shortcut_frame_t frames[VOICE_SHORTCUT_FRAMES];
    uint8_t count, overload;
    bool ended, overrun;
} voice_shortcut_clip_t;

typedef struct {
    voice_shortcut_clip_t examples[VOICE_SHORTCUT_EXAMPLES];
    uint16_t limit;
} voice_shortcut_profile_t;

/* The caller owns microphone activation. Feed fixed PCM blocks only during a
   deliberate recording session, then finish to trim silence, reject noise,
   and fit the result into the stored profile's frame budget. */
bool voice_shortcut_feed(voice_shortcut_clip_t *clip, const int16_t pcm[VOICE_SHORTCUT_BLOCK]);
bool voice_shortcut_finish(voice_shortcut_clip_t *clip);
/* Leaves an existing profile intact if the examples are inconsistent. */
bool voice_shortcut_enroll(voice_shortcut_profile_t *profile, const voice_shortcut_clip_t examples[VOICE_SHORTCUT_EXAMPLES]);
/* Check a new phrase against the other slots before replacing the edited slot. */
bool voice_shortcut_conflicts(const voice_shortcut_profile_t *draft,
                             const voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS], unsigned slot);
/* Returns an enrolled profile's index, or -1 for an unknown or ambiguous input.
   Costs are exposed so qualification can log scores without retaining audio. */
int voice_shortcut_match(const voice_shortcut_profile_t *profiles, size_t profiles_count,
                         const voice_shortcut_clip_t *probe, unsigned *cost, unsigned *margin);
