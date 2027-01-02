/* SPDX-License-Identifier: MIT */
/* What rings (ui/sdk/sounds.c) and the alarms (ui/sdk/alarm.c), for the UI's core. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/alarm.h>
#include <fw89/sound.h>

/* A call began to ring, or stopped: answered, or not. */
void ui_ring_call(bool ringing, bool answered);
void ui_ring_waiting(void);
/* The call has no radio link any more, and no sound of its own. */
void ui_ring_call_lost(void);
void ui_ring_message(void);
void ui_ring_alarm(bool on);
/* An alarm during a call, which has the sound. */
void ui_ring_alarm_in_call(void);
/* A call rings or vibrates; ui_ring_silence() ends that, not the call. */
bool ui_ring_on(void);
void ui_ring_silence(void);
/* The screen in front has tried a ringtone: the volume keys are its own until it is left. */
bool ui_ring_tried(void);
/* Any key: a message's tone ends. */
void ui_ring_key(void);
uint32_t ui_ring_tick(void);
/* Switches all ringtones off, or on again: calls, messages and the key tones, whatever the profile,
   until a profile is chosen or the phone restarts. Vibration and the alarms stay. */
void ui_ringtones_toggle(void);
/* The profiles and ringtones as they came. */
int ui_sounds_reset(void);
/* The vibration patterns of powerd/powerd.h: those this phone offers, bit N for number N (0: the
   image has none), and the one its stock rings with. */
uint32_t ui_vibrations(int *ring);
/* The pattern of a use (enum fw89_ringtone_use), and the error of saving another. */
int ui_vibration_get(int use);
int ui_vibration_set(int use, int number);
const char *ui_vibration_name(int number);
/* Plays it once: the motor's drive, 0 with a charger or a cable in, or -errno. */
int ui_vibration_try(int number);
void ui_vibration_stop(void);
/* A profile's name; one without a sound and vibration says so. */
void ui_profile_label(int id, char *buf, size_t len);
/* The status bar's icon for a profile without sound, else FW89_ICON_NONE. */
uint16_t ui_profile_icon(void);

/* The alarm that rings, while UI_SYS_ALARM is shown. */
const char *ui_alarm_label(void);
void ui_alarm_key(const struct fw89_key *k);
/* A call took the sound: the alarm is snoozed. */
void ui_alarm_interrupted(void);
/* Some alarm will ring (the status bar). */
bool ui_alarm_set(void);
uint32_t ui_alarm_tick(void);

/* UI_SYS_ALARM shows the reminder of an appointment or a birthday, not an alarm (ui/sdk/reminder.c). */
bool ui_reminder_shown(void);
struct ui_reminder_card {
	const char *title;
	char when[80], again[24]; /* again: the time the snooze is set to */
};
void ui_reminder_card(struct ui_reminder_card *out);
void ui_reminder_key(const struct fw89_key *k);
/* As a call does by the profile, with the alarm's tone, until ui_ring_alarm(false). */
void ui_ring_reminder(void);
