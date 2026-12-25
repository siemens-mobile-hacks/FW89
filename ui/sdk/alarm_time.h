/* SPDX-License-Identifier: MIT */
/* When the alarms are due, in minutes of the local time since 1970-01-01, a Thursday. */
#pragma once

#include <stdint.h>

#include <fw89/alarm.h>

#define ALARM_DAY 1440

static inline unsigned alarm_weekday(int64_t day) {
	return (unsigned)((day + 3) % 7);
}

/* The first time after `after` at which it rings; -1 when it is off. */
static inline int64_t alarm_due(const struct fw89_alarm *a, int64_t after) {
	if (!a->on)
		return -1;
	int64_t day = after / ALARM_DAY;
	for (int i = 0; i <= 7; i++, day++) {
		int64_t at = day * ALARM_DAY + a->minute;
		if (at > after && (!a->days || a->days >> alarm_weekday(day) & 1))
			return at;
	}
	return -1;
}

static inline int64_t alarm_first(const struct fw89_alarm *a, unsigned n, int64_t after) {
	int64_t first = -1;
	for (unsigned i = 0; i < n; i++) {
		int64_t at = alarm_due(&a[i], after);
		if (at >= 0 && (first < 0 || at < first))
			first = at;
	}
	return first;
}
