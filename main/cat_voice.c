#include "cat_voice.h"
#include "cat_sounds.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The peak of each sound beside the ceiling. A recording's peaks stand well
   above the rest of it, so at the same peak these are no louder than a tone:
   only the purr, the evenest of them, is held back a little. */
static const float loudness[CAT_SOUNDS] = {1.0f, 1.0f, 0.9f, 1.0f, 1.0f, 1.0f};
/* Positions in a take are counted in 65536ths of a recorded sample. A sound
   left to itself is played up to a 25th faster or slower than recorded. */
enum { ONE = 1 << 16, DRIFT = ONE / 25 };

static struct {
    const cat_take_t *take;
    float gain;
    uint64_t at;       /* where in the take the next sample out lies */
    uint32_t step;     /* how far one sample out moves on */
    uint32_t have;     /* recorded samples unpacked so far */
    int before, after; /* the last two of them: the sample out lies between */
} voice;
static uint32_t chance = 0x1234567u;
static uint8_t last_take[CAT_SOUNDS];

/* One sample of G.711 mu-law. */
static int unpack(uint8_t byte)
{
    byte = (uint8_t)~byte;
    int value = ((((byte & 0x0F) << 3) + 0x84) << ((byte & 0x70) >> 4)) - 0x84;
    return byte & 0x80 ? -value : value;
}
int cat_voice_takes(cat_says_t sound)
{
    return (int)sound < CAT_SOUNDS ? cat_take_first[sound + 1] - cat_take_first[sound] : 0;
}
size_t cat_voice_block(int16_t *out, size_t capacity, bool first, int request)
{
    if (first) {
        int sound = request & 0xFF, volume = request >> 8 & 0xFF, named = request >> 16 & 0xFF;
        if (sound >= CAT_SOUNDS) sound = CAT_SAYS_TRILL;
        int count = cat_voice_takes((cat_says_t)sound), which = 0;
        memset(&voice, 0, sizeof(voice));
        voice.step = ONE;
        if (named) which = (named - 1) % count;
        else {
            chance = chance * 1664525u + 1013904223u;
            if (count > 1) which = (int)((last_take[sound] + 1 + (chance >> 24) % (uint32_t)(count - 1)) % (uint32_t)count);
            last_take[sound] = (uint8_t)which;
            voice.step = ONE - DRIFT + (chance >> 8) % (2 * DRIFT + 1);
        }
        voice.take = &cat_takes[cat_take_first[sound] + which];
        voice.gain = loudness[sound] * (volume >= CAT_NORMAL ? CAT_VOICE_CEILING : CAT_VOICE_CEILING / 4) / voice.take->peak;
    }
    if (!voice.take) return 0;
    size_t made = 0;
    for (; made < capacity; ++made, voice.at += voice.step) {
        uint32_t whole = (uint32_t)(voice.at >> 16);
        if (whole >= voice.take->samples) break;
        while (voice.have < whole + 2) {
            voice.before = voice.after;
            voice.after = voice.have < voice.take->samples ? unpack(voice.take->data[voice.have]) : 0;
            ++voice.have;
        }
        float value = (voice.before + (voice.after - voice.before) * (float)(voice.at & (ONE - 1)) / ONE) * voice.gain;
        if (value > CAT_VOICE_CEILING) value = CAT_VOICE_CEILING;
        if (value < -CAT_VOICE_CEILING) value = -CAT_VOICE_CEILING;
        out[made] = (int16_t)lrintf(value);
    }
    return made;
}

/* Plays one request to its end: how many samples, and the loudest. */
static size_t play(int request, int *peak)
{
    int16_t block[441];
    size_t total = 0;
    *peak = 0;
    for (size_t made = cat_voice_block(block, 441, true, request); made; made = cat_voice_block(block, 441, false, 0)) {
        for (size_t n = 0; n < made; ++n)
            if (abs(block[n]) > *peak) *peak = abs(block[n]);
        if ((total += made) > 5 * CAT_VOICE_RATE) break;
    }
    return total;
}
bool cat_voice_selftest(char *message, size_t capacity)
{
    for (int sound = 0; sound < CAT_SOUNDS; ++sound) {
        int count = cat_voice_takes((cat_says_t)sound), wanted = (int)(loudness[sound] * CAT_VOICE_CEILING), peaks[2];
        if (count < 1) {
            snprintf(message, capacity, "Sound %d has no take", sound);
            return false;
        }
        for (int take = 0; take < count; ++take) {
            uint32_t samples = cat_takes[cat_take_first[sound] + take].samples;
            size_t quiet = play(cat_voice_request_take((cat_says_t)sound, CAT_QUIET, take), &peaks[0]);
            size_t total = play(cat_voice_request_take((cat_says_t)sound, CAT_NORMAL, take), &peaks[1]);
            if (total != samples || quiet != samples || total > 3 * CAT_VOICE_RATE || peaks[1] > CAT_VOICE_CEILING ||
                abs(peaks[1] - wanted) > wanted / 8 || abs(peaks[0] * 4 - peaks[1]) > peaks[1] / 16 + 8) {
                snprintf(message, capacity, "Sound %d take %d: %u samples of %u, peaks %d and %d, wanted %d", sound, take, (unsigned)total,
                         (unsigned)samples, peaks[0], peaks[1], wanted);
                return false;
            }
        }
        /* Left to itself: another take each time, a little faster or slower, and still under the ceiling. */
        const cat_take_t *before = NULL;
        for (int n = 0; n < 8; ++n) {
            size_t total = play(cat_voice_request((cat_says_t)sound, CAT_NORMAL), &peaks[1]);
            uint64_t length = (uint64_t)voice.take->samples * ONE;
            if ((count > 1 && voice.take == before) || total < length / (ONE + DRIFT) || total > length / (ONE - DRIFT) + 1 ||
                peaks[1] > CAT_VOICE_CEILING || peaks[1] < wanted / 2) {
                snprintf(message, capacity, "Sound %d by itself: %u samples of %u, peak %d, the same take twice %d", sound, (unsigned)total,
                         (unsigned)voice.take->samples, peaks[1], voice.take == before);
                return false;
            }
            before = voice.take;
        }
    }
    snprintf(message, capacity, "cat sounds=%d takes=%d ceiling=%d", CAT_SOUNDS, CAT_TAKES, CAT_VOICE_CEILING);
    return true;
}
