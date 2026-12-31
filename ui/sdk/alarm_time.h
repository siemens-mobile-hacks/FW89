/* SPDX-License-Identifier: MIT */
/* When the alarms are due. Times are minutes since 1970-01-01, a Thursday, in UTC; an alarm's own
 * time and days are of the local clock, which a zone moves in summer. */
#pragma once

#include <stdint.h>

#include <fw89/alarm.h>

/* Fixed storage layout shared with the v1-v3 files. IDs live in the v4 trailer. */
struct alarm_entry {
	uint16_t minute;
	uint8_t days;
	bool on;
	char label[FW89_ALARM_LABEL_SIZE];
};

struct alarm_policy {
	uint8_t level, snooze;
	bool vibrate, rising;
};

#define ALARM_DAY 1440

/* Local time less UTC, in minutes, at this UTC minute. */
typedef int (*alarm_zone)(int64_t utc);

static inline unsigned alarm_weekday(int64_t day) {
	return (unsigned)((day + 3) % 7);
}

/* The UTC minute of a local one. Of an hour that comes twice it is the first; one that is skipped
   moves on by what was skipped: 02:30 is 03:30. */
static inline int64_t alarm_utc(int64_t local, alarm_zone zone) {
	int before = zone(local - 2 * ALARM_DAY), after = zone(local + 2 * ALARM_DAY);
	int64_t early = local - before, late = local - after;
	if (before == after || zone(early) == before)
		return early;
	return zone(late) == after ? late : early;
}

/* The first time after `after` at which it rings; -1 when it is off. */
static inline int64_t alarm_due(const struct alarm_entry *a, int64_t after, alarm_zone zone) {
	if (!a->on)
		return -1;
	int64_t day = (after + zone(after)) / ALARM_DAY;
	for (int i = 0; i <= 8; i++, day++) {
		int64_t at = alarm_utc(day * ALARM_DAY + a->minute, zone);
		if (at > after && (!a->days || a->days >> alarm_weekday(day) & 1))
			return at;
	}
	return -1;
}

static inline int64_t alarm_first(
        const struct alarm_entry *a, unsigned n, int64_t after, alarm_zone zone) {
	int64_t first = -1;
	for (unsigned i = 0; i < n; i++) {
		int64_t at = alarm_due(&a[i], after, zone);
		if (at >= 0 && (first < 0 || at < first))
			first = at;
	}
	return first;
}
