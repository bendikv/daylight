#pragma once

#include "apps.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { VOICE_SHORTCUT_APP_ID = 54 };
extern const app_host_t voice_shortcut_host;
/* Cancel a hold and clear any unconfirmed proposal when obscured or locked. */
void voice_shortcut_interrupt(void);
void voice_shortcut_bezel_begin(void (*launch)(uint8_t));
void voice_shortcut_bezel_release(void);
void voice_shortcut_bezel_cancel(void);

#ifndef ESP_PLATFORM
/* Internal simulator fixture. Provides no microphone access. */
void voice_prompt_sim_phrase(int phrase);
void voice_prompt_sim_alarm(bool ringing);
#endif

#ifdef __cplusplus
}
#endif
