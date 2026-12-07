#include "cat_voice.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.2831853f

typedef struct { float b0, a1, a2, x1, x2, y1, y2; } band_t; /* a band-pass filter */
static struct {
    cat_says_t sound;
    float gain;
    uint32_t at, seed;
    float phase;
    band_t band;
} voice;

/* How long each sound lasts, and how loud it is beside the others. */
static const float seconds[CAT_SOUNDS] = {0.55f, 0.22f, 2.2f, 0.16f, 0.37f, 0.51f};
static const float loudness[CAT_SOUNDS] = {0.9f, 0.6f, 0.6f, 1.0f, 0.7f, 0.5f};
/* What brings each recipe's own peak to 1, measured by the self-test. */
static const float levelled[CAT_SOUNDS] = {1.893f, 2.016f, 2.290f, 1.267f, 1.279f, 1.290f};

static void tune(band_t *band, float hz, float q)
{
    float w = TAU * hz / CAT_VOICE_RATE, alpha = sinf(w) / (2 * q), a0 = 1 + alpha;
    band->b0 = alpha / a0;
    band->a1 = -2 * cosf(w) / a0;
    band->a2 = (1 - alpha) / a0;
}
static float through(band_t *band, float x)
{
    float y = band->b0 * (x - band->x2) - band->a1 * band->y1 - band->a2 * band->y2;
    band->x2 = band->x1;
    band->x1 = x;
    band->y2 = band->y1;
    band->y1 = y;
    return y;
}
static float noise(void)
{
    voice.seed = voice.seed * 1664525u + 1013904223u;
    return (int32_t)(voice.seed >> 8 & 0xFFFF) / 32768.0f - 1;
}
static float between(float a, float b, float part)
{
    return a + (b - a) * (part < 0 ? 0 : part > 1 ? 1 : part);
}
/* A voiced call: a buzz that rises and falls, through a mouth that opens and closes. */
static float call(float t, float length, float from, float peak, float to)
{
    float part = t / length;
    float hz = part < 0.35f ? between(from, peak, part / 0.35f) : between(peak, to, (part - 0.35f) / 0.65f);
    voice.phase += hz / CAT_VOICE_RATE;
    voice.phase -= floorf(voice.phase);
    if (voice.at % 32 == 0)
        tune(&voice.band, part < 0.4f ? between(900, 1900, part / 0.4f) : between(1900, 1100, (part - 0.4f) / 0.6f), 3);
    float loud = t < 0.05f ? t / 0.05f : part < 0.7f ? between(1, 0.7f, (t - 0.05f) / (0.7f * length - 0.05f)) : between(0.7f, 0, (part - 0.7f) / 0.3f);
    return through(&voice.band, 2 * voice.phase - 1) * loud;
}
/* count short bursts of hiss, one every gap seconds, each fading over burst seconds. */
static float bursts(float t, int count, float gap, float burst, float hz)
{
    if (voice.at == 0) tune(&voice.band, hz, 1.2f);
    int which = gap > 0 ? (int)(t / gap) : 0;
    float into = t - which * gap, hiss = through(&voice.band, noise());
    return which < count && into < burst ? hiss * (1 - into / burst) : 0;
}
static float sample(float t)
{
    switch (voice.sound) {
    case CAT_SAYS_MEOW: return call(t, seconds[CAT_SAYS_MEOW], 520, 780, 430);
    case CAT_SAYS_TRILL: return call(t, seconds[CAT_SAYS_TRILL], 600, 900, 820);
    case CAT_SAYS_PURR: { /* a low rattle, 24 beats a second, fading in and out */
        if (voice.at == 0) tune(&voice.band, 420, 1.0f);
        float beat = t * 24 - floorf(t * 24), edge = fminf(1, fminf(t / 0.25f, (seconds[CAT_SAYS_PURR] - t) / 0.4f));
        return through(&voice.band, noise()) * (1 - beat) * (1 - beat) * edge;
    }
    case CAT_SAYS_SNEEZE: return bursts(t, 1, 0, 0.16f, 3200);
    case CAT_SAYS_CRUNCH: return bursts(t, 3, 0.16f, 0.05f, 1800);
    case CAT_SAYS_SCRATCH: return bursts(t, 4, 0.14f, 0.09f, 2600);
    default: return 0;
    }
}
size_t cat_voice_block(int16_t *out, size_t capacity, bool first, int request)
{
    if (first) {
        memset(&voice, 0, sizeof(voice));
        int sound = request & 0xFF, volume = request >> 8;
        voice.sound = (cat_says_t)(sound < CAT_SOUNDS ? sound : CAT_SAYS_TRILL);
        voice.gain = loudness[voice.sound] * levelled[voice.sound] * (volume >= CAT_NORMAL ? CAT_VOICE_CEILING : CAT_VOICE_CEILING / 4);
        voice.seed = 0x1234567u;
    }
    uint32_t end = (uint32_t)(seconds[voice.sound] * CAT_VOICE_RATE);
    size_t made = 0;
    for (; made < capacity && voice.at < end; ++made, ++voice.at) {
        float value = sample((float)voice.at / CAT_VOICE_RATE) * voice.gain;
        if (value > CAT_VOICE_CEILING) value = CAT_VOICE_CEILING;
        if (value < -CAT_VOICE_CEILING) value = -CAT_VOICE_CEILING;
        out[made] = (int16_t)value;
    }
    return made;
}
bool cat_voice_selftest(char *message, size_t capacity)
{
    int16_t block[441];
    for (int sound = 0; sound < CAT_SOUNDS; ++sound) {
        int peaks[2] = {0, 0};
        size_t total = 0;
        for (int volume = CAT_QUIET; volume <= CAT_NORMAL; ++volume) {
            total = 0;
            for (size_t made = cat_voice_block(block, 441, true, cat_voice_request((cat_says_t)sound, (cat_volume_t)volume)); made;
                 made = cat_voice_block(block, 441, false, 0)) {
                for (size_t n = 0; n < made; ++n)
                    if (abs(block[n]) > peaks[volume - CAT_QUIET]) peaks[volume - CAT_QUIET] = abs(block[n]);
                if ((total += made) > 3 * CAT_VOICE_RATE) break;
            }
        }
        int wanted = (int)(loudness[sound] * CAT_VOICE_CEILING);
        if (total != (size_t)(seconds[sound] * CAT_VOICE_RATE) || peaks[1] > CAT_VOICE_CEILING || abs(peaks[1] - wanted) > wanted / 8 ||
            abs(peaks[0] * 4 - peaks[1]) > peaks[1] / 16 + 8) {
            snprintf(message, capacity, "Sound %d: %u samples, peaks %d and %d, wanted %d", sound, (unsigned)total, peaks[0], peaks[1], wanted);
            return false;
        }
    }
    snprintf(message, capacity, "cat sounds=%d ceiling=%d", CAT_SOUNDS, CAT_VOICE_CEILING);
    return true;
}
