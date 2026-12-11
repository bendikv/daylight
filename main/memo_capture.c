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

/* Keep shared speech centered until one microphone has five times the RMS
   level of the other. Taper the quieter input so crossing that ratio does
   not abruptly change the volume of a word. Inputs here are mean squares. */
static unsigned shared_speech_weight(uint64_t mean_l, uint64_t mean_r)
{
    const unsigned start_ratio = 25;
    uint64_t strong = mean_l > mean_r ? mean_l : mean_r;
    uint64_t weak = mean_l < mean_r ? mean_l : mean_r;
    if (strong <= start_ratio * weak) return WEIGHT_HALF;
    unsigned shift = WEIGHT_HALF;
    if (strong < (start_ratio + WEIGHT_HALF / 2) * weak)
        shift = 2 * ((unsigned)(strong / weak) - start_ratio);
    return mean_l > mean_r ? WEIGHT_HALF - shift : WEIGHT_HALF + shift;
}

static memo_meter_t mix_block(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count, bool recording)
{
    if (!count) return (memo_meter_t){0};
    uint64_t energy_l = 0, energy_r = 0;
    int64_t cross = 0;
    unsigned peak_l = 0, peak_r = 0;
    size_t saturated = 0;
    for (size_t i = 0; i < count; ++i) {
        int l = left[i], r = right[i];
        energy_l += (unsigned)(l * l);
        energy_r += (unsigned)(r * r);
        cross += l * r;
        unsigned abs_l = magnitude(l), abs_r = magnitude(r);
        if (recording && (abs_l >= CLIP_LEVEL || abs_r >= CLIP_LEVEL)) ++saturated;
        if (abs_l > peak_l) peak_l = abs_l;
        if (abs_r > peak_r) peak_r = abs_r;
    }

    unsigned target = mix->right_weight;
    bool clip_l = peak_l >= CLIP_LEVEL, clip_r = peak_r >= CLIP_LEVEL;
    unsigned blend_weight = WEIGHT_HALF;
    bool blend = false, select_clear = clip_l != clip_r;
    if (recording) {
        /* Scale before squaring. Both products fit in 64 bits for int16 PCM.
           A positive correlation above 0.5 identifies shared speech even
           when one microphone picks it up much louder than the other. */
        uint64_t mean_l = energy_l / count, mean_r = energy_r / count;
        int64_t mean_cross = cross / (int64_t)count;
        bool coherent = mean_cross > 0 && 4 * (uint64_t)(mean_cross * mean_cross) > mean_l * mean_r;
        blend = coherent || (mean_cross >= 0 && mean_l < 256 * 256 && mean_r < 256 * 256);
        if (coherent) blend_weight = shared_speech_weight(mean_l, mean_r);
        /* A few peaks in shared speech should not switch its overall gain.
           An input on the rail for most of the block has little usable audio. */
        select_clear = select_clear && saturated > count / 2;
    }
    if (select_clear && (clip_l ? peak_r : peak_l) >= 128) {
        target = clip_l ? WEIGHT_ONE : 0;
    } else if (blend) {
        target = blend_weight;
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
    if (!recording) {
        if (step < -32) step = -32;
        if (step > 32) step = 32;
    }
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

memo_meter_t memo_capture_mix(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count)
{
    /* Existing shortcut profiles were taught with this mixing policy. */
    return mix_block(mix, left, right, count, false);
}

memo_meter_t memo_recording_mix(memo_mix_t *mix, int16_t *left, const int16_t *right, size_t count)
{
    return mix_block(mix, left, right, count, true);
}

bool memo_recording_selftest(void)
{
    int16_t left[64], right[64];
    for (int loud_side = 0; loud_side < 2; ++loud_side) {
        memo_mix_t mix = {0};
        /* The same waveform with a 4:1 level difference. Introduce clipped
           peaks halfway through, then pin the loud side for a whole block. */
        for (int block = 0; block < 4; ++block) {
            for (size_t i = 0; i < 64; ++i) {
                int sign = (i & 1) ? -1 : 1;
                bool rail = block == 2 || (block != 0 && i % 8 == 0);
                int16_t loud = sign * (rail ? INT16_MAX : 16000);
                /* Final block has returning speech opposite a quiet input. */
                int16_t other = block == 3 ? ((i & 2) ? 200 : -200) : sign * 4000;
                left[i] = loud_side == 0 ? loud : other;
                right[i] = loud_side == 1 ? loud : other;
            }
            memo_meter_t level = memo_recording_mix(&mix, left, right, 64);
            unsigned weight = WEIGHT_HALF;
            int last = -10000;
            if (block == 2) {
                weight = loud_side == 0 ? WEIGHT_ONE : 0;
                last = -4000;
            } else if (block == 3) {
                weight = loud_side == 0 ? 0 : WEIGHT_ONE;
                last = -16000;
            }
            if (level.clipping != (block > 0) || mix.right_weight != weight || left[63] != last)
                return false;
        }
    }
    return true;
}
