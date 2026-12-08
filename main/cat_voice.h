#pragma once
#include "cat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The cat's six sounds are recordings of cats: a kitten's meow, a trill, a
   purr, a sneeze, kibble being eaten and claws on a wicker chair, each given
   to the public domain by whoever recorded it (LICENSES/cat-sounds.md).
   tools/cat_sounds.py writes them into main/cat_sounds.c; nothing is read
   from the card.

   A sound with more than one take never plays the same take twice running,
   and every time it is played a little faster or slower than recorded, as a
   cat never says a thing the same way twice.

   22.05 kHz mono. CAT_NORMAL peaks at the level of the timer's chime at most;
   CAT_QUIET at a quarter of that. */
enum { CAT_VOICE_RATE = 22050, CAT_VOICE_CEILING = 6000 };
static inline int cat_voice_request(cat_says_t sound, cat_volume_t volume) { return (int)sound | (int)volume << 8; }
/* The same, but take number `take` of that sound exactly as it was recorded. */
static inline int cat_voice_request_take(cat_says_t sound, cat_volume_t volume, int take)
{
    return cat_voice_request(sound, volume) | (take + 1) << 16;
}
int cat_voice_takes(cat_says_t sound);
/* Fills out with the next samples of the sound; 0 when it is over. first
   starts the sound that request names. One sound at a time. */
size_t cat_voice_block(int16_t *out, size_t capacity, bool first, int request);
/* Every take ends, stays under the ceiling, and Quiet is a quarter of Normal;
   left to itself a sound changes its take and still ends. */
bool cat_voice_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
