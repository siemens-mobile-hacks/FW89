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
void ui_ring_message(void);
void ui_ring_alarm(bool on);
/* A call rings or vibrates; ui_ring_silence() ends that, not the call. */
bool ui_ring_on(void);
void ui_ring_silence(void);
uint32_t ui_ring_tick(void);
/* The profiles and ringtones as they came. */
int ui_sounds_reset(void);
/* The clock was set: a profile for some hours ends as many hours later as before. */
void ui_sounds_clock_moved(int64_t seconds);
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
