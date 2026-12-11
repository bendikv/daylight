#include "voice_shortcut_capture.h"
#include "voice_shortcut_profiles.h"
#include "memos.h"
#include "settings.h"

#include <assert.h>
#include <math.h>
#include <string.h>

static memos_prompt_block_t feed;
static memos_prompt_end_t ended;
static bool available = true, abort_requested, released, refuses_storage;
static unsigned accepted;
static uint32_t context;

uint32_t memos_prompt_context(void) { return context; }

bool memos_prompt_start(memos_prompt_block_t callback, memos_prompt_end_t complete)
{
    if (!available || ended || (context & MEMOS_PROMPT_ALARM_ACTIVE)) return false;
    feed = callback;
    ended = complete;
    abort_requested = released = false;
    ++accepted;
    return true;
}

bool memos_prompt_listening(void) { return ended && !released; }

void memos_prompt_stop(bool discard)
{
    if (ended) {
        released = true;
        abort_requested |= discard;
    }
}

static void complete(bool valid)
{
    memos_prompt_end_t callback = ended;
    assert(callback);
    ended = NULL;
    callback(valid && !abort_requested);
}

static void phrase(void)
{
    assert(feed);
    double phase = 0.0;
    for (unsigned i = 0; i < 30; ++i) {
        int16_t pcm[VOICE_SHORTCUT_BLOCK];
        for (unsigned j = 0; j < VOICE_SHORTCUT_BLOCK; ++j) {
            phase += 6.283185307179586 * (i < 10 ? 320 : i < 20 ? 610 : 1400) / 22050.0;
            pcm[j] = (int16_t)(3200 * sin(phase));
        }
        feed(pcm);
    }
}

static uint8_t value[4000];
static size_t stored;
static void key_expected(const char *area, const char *key)
{
    assert(!strcmp(area, "voice_ptt") && !strcmp(key, "focus_v1"));
}

size_t settings_load(const char *area, const char *key, void *data, size_t capacity)
{
    key_expected(area, key);
    if (capacity < stored) return 0;
    memcpy(data, value, stored);
    return stored;
}

bool settings_write(const char *area, const char *key, const void *data, size_t size)
{
    key_expected(area, key);
    if (refuses_storage) return false;
    assert(size <= sizeof(value));
    memcpy(value, data, size);
    stored = size;
    return true;
}

bool settings_erase(const char *area, const char *key)
{
    key_expected(area, key);
    if (refuses_storage) return false;
    memset(value, 0, sizeof(value));
    stored = 0;
    return true;
}

int main(void)
{
    voice_shortcut_clip_t clip;
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_WAITING && accepted == 0);
    uint32_t before_alarm = voice_capture_context();
    assert(voice_capture_context_current(before_alarm));
    context = (context + 2) | MEMOS_PROMPT_ALARM_ACTIVE;
    assert(!voice_capture_context_current(before_alarm) && !voice_capture_context_current(context));
    assert(!voice_capture_begin() && accepted == 0);
    context &= ~MEMOS_PROMPT_ALARM_ACTIVE;
    assert(!voice_capture_context_current(before_alarm) && voice_capture_context_current(context));
    available = false;
    assert(!voice_capture_begin() && accepted == 0);
    available = true;
    assert(voice_capture_begin() && accepted == 1 && !voice_capture_begin());
    assert(voice_capture_listening());
    phrase();
    voice_capture_release();
    assert(!voice_capture_listening());
    assert(released && !abort_requested && voice_capture_take(&clip) == VOICE_CAPTURE_WAITING);
    complete(true);
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_READY && clip.count == 30);
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_WAITING);

    assert(voice_capture_begin());
    phrase();
    voice_capture_cancel(); /* Leaving the page before the codec shuts down. */
    assert(abort_requested && !voice_capture_begin());
    complete(true);
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_WAITING);
    assert(voice_capture_begin());
    phrase();
    complete(true);
    voice_capture_cancel(); /* Result completed between release and navigation. */
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_WAITING);
    assert(voice_capture_begin());
    voice_capture_release();
    complete(false);
    assert(voice_capture_take(&clip) == VOICE_CAPTURE_EMPTY);

    voice_shortcut_profile_t first = {0}, recovered;
    for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i) first.examples[i] = clip;
    assert(voice_shortcut_enroll(&first, first.examples));
    assert(voice_profile_save(0, &first));
    assert(stored == 1 + VOICE_SHORTCUT_EXAMPLES * (1 + 30 * 9));
    assert(voice_profile_load(0, &recovered));
    assert(voice_shortcut_match(&recovered, 1, &clip, NULL, NULL) == 0);
    assert(!voice_profile_load(VOICE_SHORTCUT_ACTIONS, &recovered) && !recovered.limit);

    refuses_storage = true;
    assert(!voice_profile_save(0, &first) && !voice_profile_forget(0));
    assert(voice_profile_load(0, &recovered));
    refuses_storage = false;
    size_t complete_length = stored;
    uint8_t level = value[10];
    value[10] = 64; /* Invalid level, same packed length. */
    assert(!voice_profile_load(0, &recovered) && !recovered.limit);
    value[10] = level;
    --stored;
    assert(!voice_profile_load(0, &recovered) && !recovered.limit);
    stored = complete_length + 1;
    assert(!voice_profile_load(0, &recovered) && !recovered.limit);
    stored = complete_length;
    assert(voice_profile_load(0, &recovered));
    first.examples[0].count = VOICE_PROFILE_MAX_FRAMES + 1;
    assert(!voice_profile_save(0, &first));
    assert(voice_profile_load(0, &recovered));
    assert(voice_profile_forget(0) && !voice_profile_load(0, &recovered));
}
