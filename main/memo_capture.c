#include "memo_capture.h"

enum { WEIGHT_ONE = 256, WEIGHT_HALF = 128, CLIP_LEVEL = 32700 };

static unsigned magnitude(int sample)
{
    return sample < 0 ? (unsigned)-sample : (unsigned)sample;
}

static unsigned meter_level(unsigned peak)
{
    if (peak < 128) return 0;
    unsigned octaves = 0, base = 128;
    while (peak >= base * 2) {
        base *= 2;
        ++octaves;
    }
    return (octaves * 100 + (peak - base) * 100 / base) / 8;
}

memo_meter_t memo_capture_mix(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count)
{
    if (!count) return (memo_meter_t){0};
    uint64_t energy_l = 0, energy_r = 0;
    int64_t cross = 0;
    unsigned peak_l = 0, peak_r = 0;
    for (size_t i = 0; i < count; ++i) {
        int l = left[i], r = right[i];
        energy_l += (unsigned)(l * l);
        energy_r += (unsigned)(r * r);
        cross += l * r;
        unsigned abs_l = magnitude(l), abs_r = magnitude(r);
        if (abs_l > peak_l) peak_l = abs_l;
        if (abs_r > peak_r) peak_r = abs_r;
    }

    unsigned target = mix->right_weight;
    bool clip_l = peak_l >= CLIP_LEVEL, clip_r = peak_r >= CLIP_LEVEL;
    if (clip_l != clip_r && (clip_l ? peak_r : peak_l) >= 128) {
        target = clip_l ? WEIGHT_ONE : 0;
    } else if (peak_l >= 128 || peak_r >= 128) {
        if (energy_l > 4 * energy_r) target = 0;
        else if (energy_r > 4 * energy_l) target = WEIGHT_ONE;
        /* Mix coherent speech. Opposing-polarity or uncorrelated channels can
           cancel a voice, so leave a single channel in use for those blocks. */
        else if (cross > 0 && (uint64_t)cross > (energy_l + energy_r) / 4) target = WEIGHT_HALF;
        else target = mix->right_weight > WEIGHT_HALF ? WEIGHT_ONE : 0;
    }
    if (!mix->initialized && (peak_l >= 128 || peak_r >= 128)) {
        mix->right_weight = target;
        mix->initialized = true;
    }
    int start = (int)mix->right_weight;
    int step = (int)target - start;
    if (step < -32) step = -32;
    if (step > 32) step = 32;
    mix->right_weight = (unsigned)(start + step);

    unsigned peak = 0;
    for (size_t i = 0; i < count; ++i) {
        int weight = start + step * (int)(i + 1) / (int)count;
        int combined = ((WEIGHT_ONE - weight) * left[i] + weight * right[i]) / WEIGHT_ONE;
        left[i] = (int16_t)combined;
        unsigned abs = magnitude(combined);
        if (abs > peak) peak = abs;
    }
    return (memo_meter_t){.level = (uint8_t)meter_level(peak), .clipping = clip_l || clip_r};
}
