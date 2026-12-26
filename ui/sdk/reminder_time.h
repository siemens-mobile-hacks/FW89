/* SPDX-License-Identifier: MIT */
/* When an appointment's reminders are due; the times as in alarm_time.h. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/reminder.h>

#include "alarm_time.h"

#define REMINDER_ALL_DAY (9 * 60) /* the stock's default reminder time */
#define REMINDER_BEFORE_MAX (7 * ALARM_DAY)

/* Days since 1970-01-01 and back, after Howard Hinnant's days_from_civil and civil_from_days
   (public domain). */
static inline int32_t reminder_days(int y, unsigned m, unsigned d) {
	y -= m <= 2;
	int era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	return era * 146097 + (int32_t)(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

static inline void reminder_date(int32_t day, int *y, unsigned *m, unsigned *d) {
	day += 719468;
	int era = (day >= 0 ? day : day - 146096) / 146097;
	unsigned doe = (unsigned)(day - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = (int)yoe + era * 400 + (*m <= 2);
}

/* The day in that month, 29 February as the 28th; false if the month has no such day. */
static inline bool reminder_day_in(int y, unsigned m, unsigned d, bool yearly, int32_t *out) {
	int year;
	unsigned month, day;
	*out = reminder_days(y, m, d);
	reminder_date(*out, &year, &month, &day);
	if (month == m)
		return true;
	*out = reminder_days(y, 2, 28);
	return yearly;
}

/* The first day of the appointment that isn't before `from`, or -1. */
static inline int32_t reminder_next_day(const struct fw89_reminder *r, int32_t from) {
	int32_t at;
	int y, fy;
	unsigned m, d, fm, fd;
	if (from <= r->day)
		return r->day;
	switch (r->repeat) {
		case FW89_REMINDER_DAILY:
			return from;
		case FW89_REMINDER_WEEKLY:
			return from + (7 - (from - r->day) % 7) % 7;
		case FW89_REMINDER_MONTHLY:
		case FW89_REMINDER_YEARLY:
			break;
		default:
			return -1;
	}
	reminder_date(r->day, &y, &m, &d);
	reminder_date(from, &fy, &fm, &fd);
	bool yearly = r->repeat == FW89_REMINDER_YEARLY;
	for (int i = 0; i < 4; i++) {
		if (yearly) {
			if (reminder_day_in(fy + i, m, d, true, &at) && at >= from)
				return at;
		} else {
			unsigned month = fm - 1 + (unsigned)i;
			if (reminder_day_in(fy + (int)(month / 12), month % 12 + 1, d, false, &at) && at >= from)
				return at;
		}
	}
	return -1;
}

/* The first reminder after `after`, -1 for none; *day is the appointment's then. */
static inline int64_t reminder_due(
        const struct fw89_reminder *r, int64_t after, alarm_zone zone, int32_t *day) {
	int32_t from = (int32_t)((after + zone(after)) / ALARM_DAY);
	for (int i = 0; i < 12; i++, from = *day + 1) {
		*day = reminder_next_day(r, from);
		if (*day < 0 && r->day != *day)
			return -1;
		int64_t local = (int64_t)*day * ALARM_DAY;
		if (r->minute < 0)
			local += REMINDER_ALL_DAY - r->before / ALARM_DAY * ALARM_DAY;
		else
			local += r->minute - r->before;
		int64_t at = alarm_utc(local, zone);
		if (at > after)
			return at;
		if (r->repeat == FW89_REMINDER_ONCE)
			return -1;
	}
	return -1;
}
