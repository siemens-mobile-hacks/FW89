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

enum fw89_profile_id {
	FW89_PROFILE_NORMAL,
	FW89_PROFILE_MEETING,
	FW89_PROFILE_OUTDOORS,
	FW89_PROFILE_SILENT,
	FW89_PROFILES,
};

#define FW89_STRUCT_V_PROFILE 1
struct fw89_profile {
	uint8_t ring;    /* calls: 0 .. FW89_VOLUME_MAX (fw89/audio.h), 0 is silent */
	uint8_t message; /* messages, as ring */
	bool vibrate;
	bool rising; /* calls start quietly */
};

int fw89_profile_current(void);
/* Changes the profile, for so many minutes (then the one before returns) or for good with 0. */
int fw89_profile_use(int id, unsigned minutes);
/* Minutes until the profile before returns, rounded up; 0 when it doesn't. */
unsigned fw89_profile_left(void);
int fw89_profile_get(int id, struct fw89_profile *out);
int fw89_profile_set(int id, const struct fw89_profile *profile);
/* Its name in the UI's language. */
const char *fw89_profile_name(int id);

enum fw89_ringtone_use {
	FW89_RINGTONE_CALL,
	FW89_RINGTONE_MESSAGE,
	FW89_RINGTONE_ALARM,
	FW89_RINGTONE_USES,
};

#define FW89_RINGTONES 6 /* built in: "tone:0" .. "tone:5" */
#define FW89_RINGTONE_MAX 256

/* A ringtone is a built-in one ("tone:N"), one of the stock firmware's from the phone's own flash
   ("stock:N" from 1, SDK 0.83) or a sound file's path. A file that is gone or can't play rings with
   the use's built-in one. */
void fw89_ringtone_get(int use, char *buf, size_t len);
/* NULL for the default. 0, or -EINVAL, -E2BIG, or the error of the save. */
int fw89_ringtone_set(int use, const char *tone);
/* The built-in one's name, or the file's. */
void fw89_ringtone_name(const char *tone, char *buf, size_t len);
/* Plays a round of it to try it, 10 s at most; -EBUSY in a call. Another one, fw89_ringtone_stop, or
   leaving the app ends it. */
int fw89_ringtone_try(const char *tone, unsigned level);
void fw89_ringtone_stop(void);
/* A screen that chooses the ringtone of a use. */
fw89_screen *fw89_ringtone_pick(fw89_app *app, int use);

/* How the phone vibrates for a use of enum fw89_ringtone_use: one of the patterns of its stock
   firmware (SDK 0.97). The chosen one's name, and a screen that chooses it. */
const char *fw89_vibration_name(int use);
fw89_screen *fw89_vibration_pick(fw89_app *app, int use);
