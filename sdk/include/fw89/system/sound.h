/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/sound.h>

#ifdef __cplusplus
extern "C" {
#endif

int fw89_sound_profile_set(int id, const struct fw89_sound_profile *profile);

/* A screen that chooses the ringtone of a use. */
fw89_screen *fw89_ringtone_picker_push(fw89_app *app, int use);

/* How the phone vibrates for a use of enum fw89_ringtone_use: one of the patterns of its stock
   firmware (SDK 0.97). The chosen one's name, and a screen that chooses it. */
const char *fw89_vibration_pattern_name(int use);

fw89_screen *fw89_vibration_pattern_picker_push(fw89_app *app, int use);

#ifdef __cplusplus
}
#endif
