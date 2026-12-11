#include "voice_shortcut.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool pattern(voice_shortcut_clip_t *clip, const int sequence[3], unsigned stretch, unsigned delay, unsigned height)
{
    *clip = (voice_shortcut_clip_t){0};
    int16_t pcm[VOICE_SHORTCUT_BLOCK];
    unsigned frame = 0;
    double phase = 0.0;
    for (; frame < delay + 3 * stretch + 7; ++frame) {
        for (unsigned i = 0; i < VOICE_SHORTCUT_BLOCK; ++i) {
            if (frame < delay || frame >= delay + 3 * stretch) { pcm[i] = 0; continue; }
            unsigned part = (frame - delay) / stretch;
            phase += 6.2831853 * sequence[part] / 22050.0;
            pcm[i] = (int16_t)(height * (0.75 * sin(phase) + 0.25 * sin(2 * phase)));
        }
        assert(voice_shortcut_feed(clip, pcm));
    }
    return voice_shortcut_finish(clip);
}

static voice_shortcut_clip_t uniform_phrase(int8_t feature)
{
    voice_shortcut_clip_t clip = {.count = 13, .ended = true};
    for (unsigned i = 0; i < clip.count; ++i) {
        memset(clip.frames[i].cepstrum, feature, sizeof(clip.frames[i].cepstrum));
        clip.frames[i].level = 32;
    }
    return clip;
}

static void preserve_taught_examples(void)
{
    voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS] = {0};
    voice_shortcut_clip_t shared = uniform_phrase(8);
    voice_shortcut_clip_t old[] = {uniform_phrase(0), uniform_phrase(0), shared};
    voice_shortcut_clip_t draft[] = {uniform_phrase(13), uniform_phrase(13), shared};
    assert(voice_shortcut_enroll(&profiles[0], old));
    assert(voice_shortcut_enroll(&profiles[1], draft));
    assert(voice_shortcut_match(profiles, 1, &shared, NULL, NULL) == 0);
    assert(voice_shortcut_match(profiles, 2, &shared, NULL, NULL) == 1);
    assert(voice_shortcut_conflicts(&profiles[1], profiles, 1));
}

static void compare_all_shortcuts(void)
{
    voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS] = {0};
    voice_shortcut_clip_t first = uniform_phrase(-2);
    voice_shortcut_clip_t second = uniform_phrase(10);
    voice_shortcut_clip_t old_a[] = {first, first, first};
    voice_shortcut_clip_t old_b[] = {second, second, second};
    voice_shortcut_clip_t draft[] = {uniform_phrase(0), uniform_phrase(4), uniform_phrase(8)};
    voice_shortcut_profile_t pending = {0};
    assert(voice_shortcut_enroll(&profiles[0], old_a));
    assert(voice_shortcut_enroll(&profiles[1], old_b));
    assert(voice_shortcut_enroll(&pending, draft));
    assert(!voice_shortcut_conflicts(&pending, profiles, 0));
    assert(!voice_shortcut_conflicts(&pending, profiles, 1));
    assert(voice_shortcut_conflicts(&pending, profiles, 2));
}

static void profile_length_boundaries(void)
{
    const unsigned spans[] = {VOICE_PROFILE_MAX_FRAMES, VOICE_PROFILE_MAX_FRAMES + 1, VOICE_SHORTCUT_FRAMES};
    int16_t pcm[VOICE_SHORTCUT_BLOCK];
    for (unsigned i = 0; i < VOICE_SHORTCUT_BLOCK; ++i)
        pcm[i] = (int16_t)(3000 * sin(i * 6.2831853 * 370 / 22050));
    for (size_t i = 0; i < sizeof(spans) / sizeof(spans[0]); ++i) {
        voice_shortcut_clip_t clip = {0};
        for (unsigned j = 0; j < spans[i]; ++j) assert(voice_shortcut_feed(&clip, pcm));
        assert(voice_shortcut_finish(&clip));
        assert(clip.count == VOICE_PROFILE_MAX_FRAMES);
        assert(clip.frames[clip.count - 1].level == 63);
        assert(clip.frames[clip.count].level == 0);
    }
}

int main(void)
{
    preserve_taught_examples();
    compare_all_shortcuts();
    profile_length_boundaries();
    voice_shortcut_clip_t clip = {0};
    int16_t pcm[VOICE_SHORTCUT_BLOCK] = {0};
    for (unsigned j = 0; j < 50; ++j) assert(voice_shortcut_feed(&clip, pcm));
    assert(!voice_shortcut_finish(&clip));

    clip = (voice_shortcut_clip_t){0};
    for (unsigned i = 0; i < VOICE_SHORTCUT_BLOCK; ++i) pcm[i] = i % 2 ? INT16_MIN : INT16_MAX;
    for (unsigned j = 0; j < 40; ++j) assert(voice_shortcut_feed(&clip, pcm));
    assert(!voice_shortcut_finish(&clip));

    clip = (voice_shortcut_clip_t){0};
    for (unsigned j = 0; j < VOICE_SHORTCUT_FRAMES; ++j) assert(voice_shortcut_feed(&clip, pcm));
    assert(!voice_shortcut_feed(&clip, pcm));
    assert(!voice_shortcut_finish(&clip));

    static voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS];
    const int sequence1[3] = {320, 610, 1400}, sequence2[3] = {1000, 400, 320};
    const int distant[3] = {3000, 3500, 2600};
    voice_shortcut_clip_t items[3];
    for (unsigned i = 0; i < 3; ++i) assert(pattern(&items[i],sequence1,9+i,5+i,3000 + i*200));
    assert(voice_shortcut_enroll(&profiles[0], items));
    assert(pattern(&clip, sequence1, 11, 1, 2000));
    assert(voice_shortcut_match(profiles, 1, &clip, NULL, NULL) == 0);

    assert(pattern(&items[2], sequence2, 10, 4, 3000));
    assert(!voice_shortcut_enroll(&profiles[0], items));
    assert(voice_shortcut_match(profiles, 1, &clip, NULL, NULL) == 0);
    for (unsigned i = 0; i < 3; ++i) assert(pattern(&items[i],sequence2,9+i,5+i,3000 + i*200));
    assert(voice_shortcut_enroll(&profiles[1], items));
    assert(!voice_shortcut_conflicts(&profiles[0], profiles, 0));
    assert(voice_shortcut_match(profiles, 2, &clip, NULL, NULL) == 0);
    assert(pattern(&clip, sequence2, 10, 5, 4500));
    assert(voice_shortcut_match(profiles, 2, &clip, NULL, NULL) == 1);
    assert(pattern(&clip, distant, 10, 7, 4000));
    assert(voice_shortcut_match(profiles, 2, &clip, NULL, NULL) == -1);

    for (unsigned i = 0; i < 3; ++i) {
        assert(pattern(&items[i], sequence1, 30 + i, 3, 3000));
        assert(items[i].count == VOICE_PROFILE_MAX_FRAMES);
    }
    assert(voice_shortcut_enroll(&profiles[0], items));
    assert(pattern(&clip, sequence1, 27, 4, 3400));
    assert(voice_shortcut_match(profiles, 1, &clip, NULL, NULL) == 0);
    assert(pattern(&clip, distant, 28, 4, 3400));
    assert(voice_shortcut_match(profiles, 1, &clip, NULL, NULL) == -1);

    for (unsigned i = 0; i < 3; ++i) assert(pattern(&items[i],sequence1,8+i,7+i,3600 + i*200));
    assert(voice_shortcut_enroll(&profiles[0], items));
    assert(voice_shortcut_enroll(&profiles[1], items));
    assert(voice_shortcut_conflicts(&profiles[0], profiles, 0));
    assert(voice_shortcut_conflicts(&profiles[1], profiles, 1));
    profiles[1] = profiles[0];
    assert(pattern(&clip, sequence1, 10, 7, 3000));
    assert(voice_shortcut_match(profiles, 2, &clip, NULL, NULL) < 0);
    printf("Silence, clipped, overflow, level/time variations, inconsistent enrollment, unseen and ambiguous cases passed. Clip %zu B, profile %zu B.\n",
           sizeof(clip), sizeof(profiles[0]));
}
