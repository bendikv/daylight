/* Written by tools/cat_sounds.py. Do not edit. */
#pragma once
#include "cat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The cat's sounds as recorded: 22050 Hz, mono, eight bits a sample (G.711
   mu-law). */
enum { CAT_TAKES = 10, CAT_TAKE_LONGEST = 50494 };
typedef struct {
    const uint8_t *data;
    uint32_t samples;
    int16_t peak; /* its loudest sample once unpacked */
} cat_take_t;
extern const cat_take_t cat_takes[CAT_TAKES];
/* The takes of sound s are cat_take_first[s] up to cat_take_first[s + 1]. */
extern const uint8_t cat_take_first[CAT_SOUNDS + 1];

#ifdef __cplusplus
}
#endif
