#pragma once

#include "voice_shortcut.h"

/* Persist only normalized features in the existing on-device settings partition. */
bool voice_profile_load(unsigned slot, voice_shortcut_profile_t *profile);
bool voice_profile_save(unsigned slot, const voice_shortcut_profile_t *profile);
bool voice_profile_forget(unsigned slot);
