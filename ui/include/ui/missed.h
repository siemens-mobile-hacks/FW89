/* SPDX-License-Identifier: MIT */
/*
 * What the user hasn't seen yet: calls, alarms and reminders (doc/ui/README.md, "Missed"). It is in
 * a file until its notice was closed, so a restart shows it again. UI thread only.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/reminder.h>

enum missed_kind { MISSED_ALARM, MISSED_REMINDER, MISSED_BIRTHDAY, MISSED_KINDS };

struct missed_item {
	uint32_t at;    /* an alarm's time, Unix; 0 for the others */
	int32_t day;    /* an appointment's, as in struct fw89_reminder */
	int16_t minute;
	uint8_t kind;
	char text[FW89_REMINDER_TEXT]; /* "": an alarm without a name */
};

void ui_missed_call(const char *number, uint32_t when);
/* One that waits already is not taken twice. ui_missed_save() after the last of them, before the file
   of what they come from: a power cut between the two loses none. */
void ui_missed_add(const struct missed_item *item);
/* So many that can only be counted. */
void ui_missed_more(unsigned n);
void ui_missed_save(void);
/* Shows what waits once the phone is on: from the UI's tick. */
void ui_missed_tick(void);
unsigned ui_missed_count(void);
