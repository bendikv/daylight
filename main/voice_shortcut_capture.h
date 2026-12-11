#pragma once

#include "voice_shortcut.h"

typedef enum { VOICE_CAPTURE_WAITING, VOICE_CAPTURE_EMPTY, VOICE_CAPTURE_READY } voice_capture_result_t;

/* Only the push-to-talk press may call begin. Take, release and cancel run on
   the UI thread. The backend hands up features once the microphone is closed. */
bool voice_capture_begin(void);
uint32_t voice_capture_context(void);
bool voice_capture_context_current(uint32_t expected);
bool voice_capture_listening(void);
void voice_capture_release(void);
void voice_capture_cancel(void);
voice_capture_result_t voice_capture_take(voice_shortcut_clip_t *clip);
