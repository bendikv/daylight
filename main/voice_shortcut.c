#include "voice_shortcut.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    FFT_SIZE = 256, BAND_COUNT = 16, MIN_FRAMES = 13,
    MIN_SPEECH_LEVEL = 70, GOOD_EXAMPLES_MAX = 45, MAX_MATCH_COST = 70,
    INFINITY_COST = 1000000, WARP_RADIUS = 6,
};
static const uint8_t band_edges[BAND_COUNT + 2] = {2,4,6,8,10,13,16,19,23,28,33,39,46,55,65,76,91,110};
/* Q7 cosine coefficients for mel cepstrum terms 1 through 8. */
static const int8_t dct[VOICE_SHORTCUT_COEFFICIENTS][BAND_COUNT] = {
    {126, 122, 112, 98, 81, 60, 37, 12, -12, -37, -60, -81, -98, -112, -122, -126},
    {125, 106, 71, 25, -25, -71, -106, -125, -125, -106, -71, -25, 25, 71, 106, 125},
    {122, 81, 12, -60, -112, -126, -98, -37, 37, 98, 126, 112, 60, -12, -81, -122},
    {117, 49, -49, -117, -117, -49, 49, 117, 117, 49, -49, -117, -117, -49, 49, 117},
    {112, 12, -98, -122, -37, 81, 126, 60, -60, -126, -81, 37, 122, 98, -12, -112},
    {106, -25, -125, -71, 71, 125, 25, -106, -106, 25, 125, 71, -71, -125, -25, 106},
    {98, -60, -122, 12, 126, 37, -112, -81, 81, 112, -37, -126, -12, 122, 60, -98},
    {90, -90, -90, 90, 90, -90, -90, 90, 90, -90, -90, 90, 90, -90, -90, 90},
};

static void transform(float real[FFT_SIZE], float imag[FFT_SIZE])
{
    for (unsigned length = 2; length <= FFT_SIZE; length *= 2) {
        unsigned half = length / 2;
        float angle = -6.28318530718f / (float)length;
        float cosine = cosf(angle), sine = sinf(angle);
        float dr = 1.0f, di = 0.0f;
        for (unsigned i = 0; i < half; ++i) {
            for (unsigned j = i; j < FFT_SIZE; j += length) {
                unsigned k = j + half;
                float a = dr * real[k] - di * imag[k], b = dr * imag[k] + di * real[k];
                real[k] = real[j] - a;
                imag[k] = imag[j] - b;
                real[j] += a;
                imag[j] += b;
            }
            float next = dr * cosine - di * sine;
            di = dr * sine + di * cosine;
            dr = next;
        }
    }
}

static void extract(voice_shortcut_frame_t *frame, const int16_t *pcm)
{
    float real[FFT_SIZE] = {0}, imaginary[FFT_SIZE] = {0};
    float angle = 6.28318530718f / (VOICE_SHORTCUT_BLOCK / 2 - 1);
    float cosine = cosf(angle), sine = sinf(angle), wr = 1.0f, wi = 0.0f;
    float previous = 0.0f;
    unsigned reverse = 0;
    for (unsigned i = 0; i < VOICE_SHORTCUT_BLOCK / 2; ++i) {
        float current = (float)((int)pcm[2 * i] + pcm[2 * i + 1]) * 0.5f;
        real[reverse] = (current - 0.9f * previous) * (0.5f - 0.5f * wr);
        previous = current;
        unsigned bit = FFT_SIZE / 2;
        while (reverse & bit) { reverse ^= bit; bit >>= 1; }
        reverse ^= bit;
        float next = wr * cosine - wi * sine;
        wi = wr * sine + wi * cosine;
        wr = next;
    }
    transform(real, imaginary);
    float energies[BAND_COUNT], total = 0.0f;
    for (unsigned k = band_edges[0]; k <= band_edges[BAND_COUNT + 1]; ++k)
        real[k] = real[k] * real[k] + imaginary[k] * imaginary[k];
    for (unsigned band = 0; band < BAND_COUNT; ++band) {
        unsigned lo = band_edges[band], center = band_edges[band + 1], hi = band_edges[band + 2];
        float energy = 0.0f;
        for (unsigned k = lo + 1; k < center; ++k) energy += real[k] * (float)(k - lo) / (float)(center - lo);
        for (unsigned k = center; k < hi; ++k) energy += real[k] * (float)(hi - k) / (float)(hi - center);
        energies[band] = energy;
        total += energy;
    }
    float floor = total * 0.001f + 1.0f;
    for (unsigned band = 0; band < BAND_COUNT; ++band) energies[band] = log2f(1.0f + energies[band] / floor);
    for (unsigned i = 0; i < VOICE_SHORTCUT_COEFFICIENTS; ++i) {
        float term = 0.0f;
        for (unsigned band = 0; band < BAND_COUNT; ++band) term += energies[band] * dct[i][band];
        int quantized = (int)lroundf(term * (28.0f / (127.0f * (float)BAND_COUNT)));
        if (quantized < INT8_MIN) quantized = INT8_MIN;
        if (quantized > INT8_MAX) quantized = INT8_MAX;
        frame->cepstrum[i] = (int8_t)quantized;
    }
}

bool voice_shortcut_feed(voice_shortcut_clip_t *clip, const int16_t pcm[VOICE_SHORTCUT_BLOCK])
{
    if (clip->ended) return false;
    if (clip->count == VOICE_SHORTCUT_FRAMES) {
        clip->overrun = true;
        return false;
    }
    unsigned sum = 0, clipped = 0;
    for (size_t i = 0; i < VOICE_SHORTCUT_BLOCK; ++i) {
        unsigned amplitude = (unsigned)abs((int)pcm[i]);
        sum += amplitude;
        if (amplitude >= 32700) ++clipped;
    }
    voice_shortcut_frame_t *frame = &clip->frames[clip->count++];
    frame->level = (uint16_t)(sum / VOICE_SHORTCUT_BLOCK);
    if (frame->level >= MIN_SPEECH_LEVEL / 2) extract(frame, pcm);
    else memset(frame->cepstrum, 0, sizeof(frame->cepstrum));
    if (clipped > VOICE_SHORTCUT_BLOCK / 20) ++clip->overload;
    return true;
}

static void fit_profile(voice_shortcut_clip_t *clip, unsigned first, unsigned last)
{
    unsigned span = last - first + 1;
    if (span <= VOICE_PROFILE_MAX_FRAMES) {
        memmove(clip->frames, clip->frames + first, span * sizeof(clip->frames[0]));
        clip->count = (uint8_t)span;
        return;
    }
    /* Pool adjacent feature frames across the trimmed span. Bins contain
       at most two source frames, and we consume them before overwriting. */
    _Static_assert(VOICE_SHORTCUT_FRAMES <= 2 * VOICE_PROFILE_MAX_FRAMES, "Use wider pooling bins for longer captures");
    for (unsigned i = 0; i < VOICE_PROFILE_MAX_FRAMES; ++i) {
        unsigned start = first + i * span / VOICE_PROFILE_MAX_FRAMES;
        unsigned end = first + (i + 1) * span / VOICE_PROFILE_MAX_FRAMES;
        voice_shortcut_frame_t frame = clip->frames[start];
        if (end - start == 2) {
            const voice_shortcut_frame_t *next = &clip->frames[start + 1];
            for (unsigned j = 0; j < VOICE_SHORTCUT_COEFFICIENTS; ++j)
                frame.cepstrum[j] = (int8_t)(((int)frame.cepstrum[j] + next->cepstrum[j]) / 2);
            frame.level = (uint16_t)(((unsigned)frame.level + next->level) / 2);
        }
        clip->frames[i] = frame;
    }
    clip->count = VOICE_PROFILE_MAX_FRAMES;
}

bool voice_shortcut_finish(voice_shortcut_clip_t *clip)
{
    if (clip->ended) return clip->count >= MIN_FRAMES;
    clip->ended = true;
    unsigned loudest[3] = {0};
    for (unsigned i = 0; i < clip->count; ++i) {
        unsigned level = clip->frames[i].level;
        for (unsigned j = 0; j < 3; ++j) if (level > loudest[j]) {
            unsigned displaced = loudest[j];
            loudest[j] = level;
            level = displaced;
        }
    }
    unsigned peak = loudest[2];
    unsigned gate = peak / 10;
    if (gate < MIN_SPEECH_LEVEL) gate = MIN_SPEECH_LEVEL;
    unsigned first = clip->count, last = 0, voiced = 0;
    for (unsigned i = 0; i < clip->count; ++i) {
        if (clip->frames[i].level < gate) continue;
        if (first == clip->count) first = i;
        last = i;
        ++voiced;
    }
    if (clip->overrun || voiced < MIN_FRAMES || clip->overload > voiced / 4) {
        clip->count = 0;
        return false;
    }
    fit_profile(clip, first, last);
    for (unsigned i = 0; i < clip->count; ++i) {
        unsigned level = clip->frames[i].level;
        clip->frames[i].level = (uint16_t)((level > peak ? peak : level) * 63 / peak);
    }
    memset(clip->frames + clip->count, 0, (VOICE_SHORTCUT_FRAMES - clip->count) * sizeof(clip->frames[0]));
    return true;
}

static unsigned frame_cost(const voice_shortcut_frame_t *a, const voice_shortcut_frame_t *b)
{
    unsigned spectral = 0;
    for (unsigned i = 0; i < VOICE_SHORTCUT_COEFFICIENTS; ++i)
        spectral += (unsigned)abs(a->cepstrum[i] - b->cepstrum[i]);
    spectral /= VOICE_SHORTCUT_COEFFICIENTS;
    return spectral + spectral * spectral / 4 + (unsigned)abs((int)a->level - b->level) / 8;
}

static unsigned lesser(unsigned a, unsigned b) { return a < b ? a : b; }

static unsigned clip_cost(const voice_shortcut_clip_t *a, const voice_shortcut_clip_t *b)
{
    unsigned n = a->count, m = b->count;
    if (!a->ended || !b->ended || n < MIN_FRAMES || m < MIN_FRAMES ||
        n > VOICE_SHORTCUT_FRAMES || m > VOICE_SHORTCUT_FRAMES ||
        n > m + m / 2 || m > n + n / 2) return INFINITY_COST;
    unsigned rows[2][VOICE_SHORTCUT_FRAMES + 1], *last = rows[0], *next = rows[1];
    last[0] = 0;
    for (unsigned j = 1; j <= m; ++j) last[j] = INFINITY_COST;
    for (unsigned i = 1; i <= n; ++i) {
        unsigned middle = (i * m + n / 2) / n;
        unsigned low = middle > WARP_RADIUS ? middle - WARP_RADIUS : 1, high = lesser(m, middle + WARP_RADIUS);
        for (unsigned j = 0; j <= m; ++j) next[j] = INFINITY_COST;
        for (unsigned j = low; j <= high; ++j) {
            unsigned move = lesser(last[j - 1], lesser(last[j], next[j - 1]) + 6);
            next[j] = move + frame_cost(&a->frames[i - 1], &b->frames[j - 1]);
        }
        unsigned *swap = last;
        last = next;
        next = swap;
    }
    if (last[m] >= INFINITY_COST) return INFINITY_COST;
    return (2 * last[m] + (n + m) / 2) / (n + m);
}

bool voice_shortcut_enroll(voice_shortcut_profile_t *profile, const voice_shortcut_clip_t examples[VOICE_SHORTCUT_EXAMPLES])
{
    unsigned worst = 0;
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i) for (unsigned j = 0; j < i; ++j) {
        unsigned cost = clip_cost(&examples[i], &examples[j]);
        if (cost > GOOD_EXAMPLES_MAX) return false;
        if (cost > worst) worst = cost;
    }
    memmove(profile->examples, examples, sizeof(profile->examples));
    profile->limit = (uint16_t)lesser(MAX_MATCH_COST, worst + 4);
    return true;
}

static unsigned profile_cost(const voice_shortcut_profile_t *profile, const voice_shortcut_clip_t *probe)
{
    unsigned a = clip_cost(probe, &profile->examples[0]);
    unsigned b = clip_cost(probe, &profile->examples[1]);
    unsigned c = clip_cost(probe, &profile->examples[2]);
    unsigned low = lesser(a, b), high = a > b ? a : b;
    return c < low ? low : lesser(c, high);
}

static bool distinct_cost(unsigned best, unsigned other)
{
    return other > best && other - best >= 5 && (best + 1) * 5 < other * 4;
}

static bool changes_taught_example(const voice_shortcut_profile_t *profile, const voice_shortcut_profile_t *draft)
{
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i) {
        const voice_shortcut_clip_t *clip = &profile->examples[i];
        unsigned expected = profile_cost(profile, clip);
        if (expected <= profile->limit && !distinct_cost(expected, profile_cost(draft, clip)))
            return true;
    }
    return false;
}

bool voice_shortcut_conflicts(const voice_shortcut_profile_t *draft,
                             const voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS], unsigned slot)
{
    if (!draft->limit) return false;
    unsigned expected[VOICE_SHORTCUT_EXAMPLES], ambiguous = 0;
    bool contested[VOICE_SHORTCUT_EXAMPLES] = {0};
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i)
        expected[i] = profile_cost(draft, &draft->examples[i]);
    for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i) {
        if (i == slot || !profiles[i].limit) continue;
        if (changes_taught_example(&profiles[i], draft)) return true;
        /* Count a contested example once, even if multiple slots could win. */
        for (unsigned j = 0; j < VOICE_SHORTCUT_EXAMPLES; ++j) {
            if (contested[j] || distinct_cost(expected[j], profile_cost(&profiles[i], &draft->examples[j]))) continue;
            contested[j] = true;
            if (++ambiguous > VOICE_SHORTCUT_EXAMPLES / 2) return true;
        }
    }
    return false;
}

int voice_shortcut_match(const voice_shortcut_profile_t *profiles, size_t profiles_count,
                         const voice_shortcut_clip_t *probe, unsigned *cost, unsigned *margin)
{
    unsigned best = INFINITY_COST, second = INFINITY_COST;
    int index = -1;
    if (profiles_count > VOICE_SHORTCUT_ACTIONS) profiles_count = VOICE_SHORTCUT_ACTIONS;
    for (size_t i = 0; i < profiles_count; ++i) {
        if (!profiles[i].limit) continue;
        unsigned score = profile_cost(&profiles[i], probe);
        if (score < best) {
            second = best;
            best = score;
            index = (int)i;
        } else if (score < second) second = score;
    }
    if (cost) *cost = best;
    if (margin) *margin = second - best;
    if (index < 0 || best > profiles[index].limit || !distinct_cost(best, second)) return -1;
    return index;
}
