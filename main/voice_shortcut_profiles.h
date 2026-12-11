#pragma once

#include "voice_shortcut.h"

/* Persist only normalized features. A short taught phrase keeps the entire
   four-slot library bounded in the existing on-device settings partition. */
enum { VOICE_PROFILE_MAX_FRAMES = 68 };
bool voice_profile_load(unsigned slot, voice_shortcut_profile_t *profile);
bool voice_profile_save(unsigned slot, const voice_shortcut_profile_t *profile);
bool voice_profile_forget(unsigned slot);
