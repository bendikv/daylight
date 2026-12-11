#include "voice_shortcut_capture.h"
#include "memos.h"

#include <stdatomic.h>
#include <string.h>

enum { IDLE, LISTENING, DISCARDING, EMPTY, READY };
static atomic_int state;
static voice_shortcut_clip_t captured;

static void feed(const int16_t *pcm)
{
    if (atomic_load(&state) == LISTENING) voice_shortcut_feed(&captured, pcm);
}

static void finished(bool valid)
{
    int expected = LISTENING;
    int result = valid && voice_shortcut_finish(&captured) ? READY : EMPTY;
    if (atomic_compare_exchange_strong(&state, &expected, result)) return;
    memset(&captured, 0, sizeof(captured));
    atomic_store(&state, IDLE);
}

bool voice_capture_begin(void)
{
    if (atomic_load(&state) != IDLE) return false;
    atomic_store(&state, LISTENING);
    if (memos_prompt_start(feed, finished)) return true;
    atomic_store(&state, IDLE);
    return false;
}

uint32_t voice_capture_context(void) { return memos_prompt_context(); }

bool voice_capture_context_current(uint32_t expected)
{
    return !(expected & MEMOS_PROMPT_ALARM_ACTIVE) && expected == memos_prompt_context();
}

bool voice_capture_listening(void) { return memos_prompt_listening(); }

void voice_capture_release(void) { memos_prompt_stop(false); }

void voice_capture_cancel(void)
{
    int expected = LISTENING;
    if (atomic_compare_exchange_strong(&state, &expected, DISCARDING)) {
        memos_prompt_stop(true);
    } else if (expected == READY || expected == EMPTY) {
        memset(&captured, 0, sizeof(captured));
        atomic_store(&state, IDLE);
    }
}

voice_capture_result_t voice_capture_take(voice_shortcut_clip_t *clip)
{
    int status = atomic_load(&state);
    if (status != READY && status != EMPTY) return VOICE_CAPTURE_WAITING;
    if (status == READY) *clip = captured;
    memset(&captured, 0, sizeof(captured));
    atomic_store(&state, IDLE);
    return status == READY ? VOICE_CAPTURE_READY : VOICE_CAPTURE_EMPTY;
}
