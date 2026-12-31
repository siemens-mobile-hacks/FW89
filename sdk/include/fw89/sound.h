/* SPDX-License-Identifier: MIT */
/*
 * What the phone does when it calls for attention (doc/ui/README.md, "Sound profiles"): the
 * profiles and the ringtones. Calls, messages and alarms use them by themselves. UI thread only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif


#define FW89_SOUND_PROFILE_PERMANENT 0u
enum fw89_sound_profile_id {
	FW89_SOUND_PROFILE_NORMAL,
	FW89_SOUND_PROFILE_MEETING,
	FW89_SOUND_PROFILE_OUTDOORS,
	FW89_SOUND_PROFILE_SILENT,
	FW89_SOUND_PROFILE_COUNT,
};

#define FW89_STRUCT_V_SOUND_PROFILE 1
struct fw89_sound_profile {
	uint8_t ring_volume;    /* calls: 0 .. FW89_VOLUME_MAX (fw89/audio.h), 0 is silent */
	uint8_t message_volume; /* messages, as ring_volume */
	bool vibrate;
	bool rising_volume; /* calls start quietly */
};

enum fw89_sound_profile_id fw89_sound_profile_current(void);
/* Changes the profile, for so many minutes (then the one before returns) or for good with 0. */
int fw89_sound_profile_activate(enum fw89_sound_profile_id id, unsigned minutes);
/* Minutes until the profile before returns, rounded up; 0 when it doesn't. */
unsigned fw89_sound_profile_minutes_left(void);
int fw89_sound_profile_get(enum fw89_sound_profile_id id, struct fw89_sound_profile *out);
/* Its name in the UI's language. */
const char *fw89_sound_profile_name(enum fw89_sound_profile_id id);

enum fw89_ringtone_use {
	FW89_RINGTONE_CALL,
	FW89_RINGTONE_MESSAGE,
	FW89_RINGTONE_ALARM,
	FW89_RINGTONE_USE_COUNT,
};

#define FW89_RINGTONE_BUILT_IN_COUNT 6 /* built in: "tone:0" .. "tone:5" */
#define FW89_RINGTONE_SIZE 256

/* A ringtone is a built-in one ("tone:N"), one of the stock firmware's from the phone's own flash
   ("stock:N" from 1, SDK 0.83) or a sound file's path. A file that is gone or can't play rings with
   the use's built-in one. */
int fw89_ringtone_get(enum fw89_ringtone_use use, char *buf, size_t len);
/* NULL for the default. 0, or -EINVAL, -E2BIG, or the error of the save. */
int fw89_ringtone_set(enum fw89_ringtone_use use, const char *tone);
/* The built-in one's name, or the file's. */
int fw89_ringtone_get_name(const char *tone, char *buf, size_t len);
/* Plays a round of it to try it, 10 s at most; -EBUSY in a call. Another one, fw89_ringtone_stop_preview, or
   leaving the app ends it. */
int fw89_ringtone_start_preview(const char *tone, unsigned level);
void fw89_ringtone_stop_preview(void);


#ifdef __cplusplus
}
#endif
