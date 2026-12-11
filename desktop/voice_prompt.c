#include "voice_shortcut_app.h"
#include "voice_shortcut.h"
#include "memos.h"

#include <math.h>
#include <string.h>

/* Simulator emits bounded synthetic envelopes instead of opening a microphone. */
static lv_timer_t *clock;
static memos_prompt_block_t feed;
static memos_prompt_end_t done;
static unsigned frames;
static int wanted = -1, active;
static double phase;
static uint32_t prompt_context;

void voice_prompt_sim_phrase(int phrase) { wanted = phrase; }

static void finish(bool valid)
{
    if (!clock) return;
    lv_timer_delete(clock);
    clock = NULL;
    done(valid);
}

void voice_prompt_sim_alarm(bool ringing)
{
    if (ringing && !(prompt_context & MEMOS_PROMPT_ALARM_ACTIVE)) {
        prompt_context = (prompt_context + 2) | MEMOS_PROMPT_ALARM_ACTIVE;
        finish(false);
    } else if (!ringing) prompt_context &= ~MEMOS_PROMPT_ALARM_ACTIVE;
}

uint32_t memos_prompt_context(void) { return prompt_context; }

static void sample(lv_timer_t *timer)
{
    (void)timer;
    static const struct {
        unsigned frames_per_tone;
        int pitches[3];
    } phrases[] = {
        {10, {320, 610, 1400}}, {10, {1000, 400, 320}}, {10, {420, 2300, 900}},
        {10, {3700, 2200, 500}}, {10, {2600, 1200, 3600}}, {30, {920, 2600, 480}}
    };
    int16_t pcm[VOICE_SHORTCUT_BLOCK] = {0};
    unsigned duration = active >= 0 && active < (int)(sizeof(phrases) / sizeof(phrases[0]))
                        ? phrases[active].frames_per_tone : 0;
    if (frames >= 4 && frames - 4 < 3 * duration) {
        unsigned segment = (frames - 4) / duration;
        for (unsigned i = 0; i < VOICE_SHORTCUT_BLOCK; ++i) {
            phase += 6.283185307179586 * phrases[active].pitches[segment] / 22050.0;
            pcm[i] = (int16_t)(3000.0 * (0.75 * sin(phase) + 0.25 * sin(2.0 * phase)));
        }
    }
    feed(pcm);
    if (++frames >= VOICE_SHORTCUT_FRAMES) finish(true);
}

bool memos_prompt_start(memos_prompt_block_t block, memos_prompt_end_t callback)
{
    if (clock || (prompt_context & MEMOS_PROMPT_ALARM_ACTIVE)) return false;
    active = wanted;
    frames = 0;
    phase = 0.0;
    feed = block;
    done = callback;
    clock = lv_timer_create(sample, 20, NULL);
    return clock != NULL;
}

bool memos_prompt_listening(void) { return clock != NULL; }

void memos_prompt_stop(bool discard) { finish(!discard); }
