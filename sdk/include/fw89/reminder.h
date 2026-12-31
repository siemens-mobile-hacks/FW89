/* SPDX-License-Identifier: MIT */
/*
 * Reminders of appointments (SDK 0.85; doc/ui/README.md, "Reminders"). The UI shows them by itself,
 * whatever is on the screen; a phone that is off starts for them. The contacts' birthdays are
 * reminded of from the contacts (fw89/contacts.h). UI thread only.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


#define FW89_REMINDER_TEXT_SIZE     97
#define FW89_STRUCT_V_NEXT_REMINDER 1
struct fw89_next_reminder {
	uint32_t unix_time; /* notification time, in seconds */
	char text[FW89_REMINDER_TEXT_SIZE];
};

/* Copies the next firing time and text together, including birthdays. Returns -ENOENT when none is
 * scheduled. The caller owns the copy. */
int fw89_reminder_get_next(struct fw89_next_reminder *out);

#define FW89_REMINDERS     64
#define FW89_REMINDER_TEXT 97 /* bytes of UTF-8, with the NUL */

enum fw89_reminder_repeat {
	FW89_REMINDER_ONCE,
	FW89_REMINDER_DAILY,
	FW89_REMINDER_WEEKLY,
	FW89_REMINDER_MONTHLY, /* not in a month without that day */
	FW89_REMINDER_YEARLY,  /* 29 February is the 28th in other years */
};

#define FW89_STRUCT_V_REMINDER 1
struct fw89_reminder {
	int32_t day;     /* of the first time: days since 1970-01-01, of the phone's clock */
	int16_t minute;  /* of that day; -1: all day, which is reminded of at 09:00 */
	uint16_t before; /* the reminder comes so many minutes earlier, up to a week; all day: whole days */
	uint8_t repeat;  /* enum fw89_reminder_repeat */
	char text[FW89_REMINDER_TEXT];
};


#ifdef __cplusplus
}
#endif
