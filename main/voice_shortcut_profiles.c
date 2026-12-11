#include "voice_shortcut_profiles.h"
#include "settings.h"

#include <string.h>

enum {
    MIN_FRAMES = 13, MAX_LIMIT = 70, LEVEL_MAX = 63,
    FRAME_BYTES = VOICE_SHORTCUT_COEFFICIENTS + 1,
    MAX_BYTES = 1 + VOICE_SHORTCUT_EXAMPLES * (1 + VOICE_PROFILE_MAX_FRAMES * FRAME_BYTES),
};
static const char area[] = "voice_ptt";
static const char *const keys[VOICE_SHORTCUT_ACTIONS] = {"focus_v1", "alarm_v1", "tasks_v1", "notes_v1"};

static bool valid_count(unsigned count) { return count >= MIN_FRAMES && count <= VOICE_PROFILE_MAX_FRAMES; }

bool voice_profile_load(unsigned slot, voice_shortcut_profile_t *profile)
{
    memset(profile, 0, sizeof(*profile));
    if (slot >= VOICE_SHORTCUT_ACTIONS) return false;
    uint8_t data[MAX_BYTES];
    size_t size = settings_load(area, keys[slot], data, sizeof(data));
    if (!size || !data[0] || data[0] > MAX_LIMIT) return false;
    size_t at = 1;
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i) {
        if (at == size) return false;
        unsigned count = data[at++];
        if (!valid_count(count) || size - at < count * FRAME_BYTES) return false;
        voice_shortcut_clip_t *clip = &profile->examples[i];
        for (unsigned j = 0; j < count; ++j) {
            voice_shortcut_frame_t *frame = &clip->frames[j];
            memcpy(frame->cepstrum, data + at, sizeof(frame->cepstrum));
            at += sizeof(frame->cepstrum);
            frame->level = data[at++];
            if (frame->level > LEVEL_MAX) return false;
        }
        clip->count = count;
        clip->ended = true;
    }
    if (at != size) return false;
    profile->limit = data[0];
    return true;
}

bool voice_profile_save(unsigned slot, const voice_shortcut_profile_t *profile)
{
    if (slot >= VOICE_SHORTCUT_ACTIONS || !profile->limit || profile->limit > MAX_LIMIT) return false;
    uint8_t data[MAX_BYTES];
    size_t at = 0;
    data[at++] = profile->limit;
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i) {
        const voice_shortcut_clip_t *clip = &profile->examples[i];
        if (!clip->ended || !valid_count(clip->count)) return false;
        data[at++] = clip->count;
        for (unsigned j = 0; j < clip->count; ++j) {
            const voice_shortcut_frame_t *frame = &clip->frames[j];
            if (frame->level > LEVEL_MAX) return false;
            memcpy(data + at, frame->cepstrum, sizeof(frame->cepstrum));
            at += sizeof(frame->cepstrum);
            data[at++] = frame->level;
        }
    }
    return settings_write(area, keys[slot], data, at);
}

bool voice_profile_forget(unsigned slot)
{
    return slot < VOICE_SHORTCUT_ACTIONS && settings_erase(area, keys[slot]);
}
