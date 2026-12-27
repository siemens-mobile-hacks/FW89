/* SPDX-License-Identifier: MIT */
/*
 * The alarm clock (doc/ui/README.md, "Alarm"). The UI rings the alarms itself, whatever is on the
 * screen; a phone that is off starts for them. UI thread only.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FW89_ALARMS 10
#define FW89_ALARM_LABEL 49 /* bytes of UTF-8, with the NUL */

#define FW89_STRUCT_V_ALARM 1
struct fw89_alarm {
	uint16_t minute; /* of the day */
	uint8_t days;    /* bit 0 Monday .. bit 6 Sunday; 0: once, then it is off */
	bool on;
	char label[FW89_ALARM_LABEL];
};

#define FW89_STRUCT_V_ALARM_OPTIONS 1
struct fw89_alarm_options {
	uint8_t level;  /* 1 .. FW89_VOLUME_MAX, whatever the profile */
	uint8_t snooze; /* minutes, 1 .. 60 */
	bool vibrate;
	bool rising;
};

/* The alarms into out (room for FW89_ALARMS), and how many. */
unsigned fw89_alarms_get(struct fw89_alarm *out);
/* Replaces them all. An alarm that is snoozed stays so while it is still there, with its time, days
   and label, and wasn't switched off. 0, -EINVAL, or the error of the save, which leaves the old
   ones. */
int fw89_alarms_set(const struct fw89_alarm *alarms, unsigned count);
void fw89_alarm_options_get(struct fw89_alarm_options *out);
int fw89_alarm_options_set(const struct fw89_alarm_options *options);
/* Whether an alarm that nobody answers for a minute returns after the snooze time, twice at most. Off
   by default: then it is told as a missed alarm at once. (SDK 0.82) */
bool fw89_alarm_auto_snooze(void);
int fw89_alarm_auto_snooze_set(bool on);
/* Minutes until the next alarm, a snoozed one included; -1 without one. */
long fw89_alarm_next(void);
/* Rings now as an alarm does, with its tone, level and vibration, whatever the profile: a timer's
   end. label is the dialog's title. Snooze and Stop are the user's; unanswered for a minute it is
   told as a missed alarm. 0, -EAGAIN while the phone starts, -EINVAL for a label that is empty or
   too long, -EBUSY when FW89_ALARMS already ring or are snoozed. (SDK 0.73) */
int fw89_alarm_ring(const char *label);

/* One system countdown, independent of application lifetime. Duration and return value
   are seconds. Set a nonzero duration to reset, or pass zero for the other commands. */
enum fw89_countdown_command {
	FW89_COUNTDOWN_READ,
	FW89_COUNTDOWN_START,
	FW89_COUNTDOWN_PAUSE
};
unsigned fw89_countdown(unsigned seconds, int command, unsigned *duration, bool *running);
