#pragma once
#include "cat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The cat's six sounds, made from a swept tone and filtered noise: nothing is
   recorded. 22.05 kHz mono. CAT_NORMAL peaks at the level of the timer's
   chime at most; CAT_QUIET at a quarter of that. */
enum { CAT_VOICE_RATE = 22050, CAT_VOICE_CEILING = 6000 };
static inline int cat_voice_request(cat_says_t sound, cat_volume_t volume) { return (int)sound | (int)volume << 8; }
/* Fills out with the next samples of the sound; 0 when it is over. first
   starts the sound that request names. One sound at a time. */
size_t cat_voice_block(int16_t *out, size_t capacity, bool first, int request);
/* Every sound ends, stays under the ceiling, and Quiet is a quarter of Normal. */
bool cat_voice_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
