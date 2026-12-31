/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_STRUCT_V_DATE_TIME 1
struct fw89_date_time {
	int year;
	int month;   /* 1 to 12 */
	int day;     /* 1 to 31 */
	int weekday; /* 0 Sunday to 6 Saturday */
	int hour, minute;
};

/* The current local date and time. */
void fw89_clock_get(struct fw89_date_time *out);

/* Formats the current local date in the user’s language. */
int fw89_format_current_date(char *buffer, size_t size);

/* Formats the local clock using the status bar’s 12- or 24-hour setting. */
int fw89_format_current_time(char *buffer, size_t size);

/* Formats Unix seconds as a full local date and time, such as Sun, 6 Dec 2026, 14:41. */
int fw89_format_date_time(uint32_t unix_time, char *buffer, size_t size);

/* Formats Unix seconds for a list. Shows local time today, month and day this year, and the year
 * for other dates. */
int fw89_format_date_time_short(uint32_t unix_time, char *buffer, size_t size);

/* Formats 0–1439 minutes after local midnight using the user’s clock setting. Returns -ERANGE for
 * an invalid minute. */
int fw89_format_time_of_day(unsigned minute_of_day, char *buffer, size_t size);

/* Converts a Unix time to the phone's local time. */
int fw89_local_time_from_unix(uint32_t unix_time, struct fw89_date_time *out);

#ifdef __cplusplus
}
#endif
