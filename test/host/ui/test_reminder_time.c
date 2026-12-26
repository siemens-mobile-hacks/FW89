/* SPDX-License-Identifier: MIT */
/* When reminders are due (ui/sdk/reminder_time.h): against the Calendar app's own days of an event, and
   over a change to summer time. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../../apps/organizer/events.h"
#include "reminder_time.h"

#define DAY0 25567 /* 1970-01-01 in the calendar's days */

static int offset;
static int64_t change = INT64_MAX; /* an hour more from here on */
static int zone(int64_t utc) {
	return offset + (utc >= change ? 60 : 0);
}

/* The first reminder after `after`, looked for day by day. */
static int64_t slow(const struct event *e, int before, int64_t after, int32_t *day) {
	for (int32_t d = (int32_t)(after / ALARM_DAY) - 2; d < after / ALARM_DAY + 366 * 9; d++) {
		if (!occurs(e, d + DAY0))
			continue;
		int64_t at = (int64_t)d * ALARM_DAY + (e->minute < 0 ? 540 - before / 1440 * 1440 : e->minute - before);
		at -= offset;
		*day = d;
		if (at > after)
			return at;
	}
	return -1;
}

int main(void) {
	static const int befores[] = {0, 15, 60, 1440, 7 * 1440};
	static const int days[][3] = {{2024, 2, 29}, {2026, 1, 31}, {2026, 12, 8}, {1960, 2, 28}, {2027, 3, 1}};
	unsigned checks = 0;
	for (int32_t d = -30000; d < 90000; d += 7) {
		int y;
		unsigned m, md;
		reminder_date(d, &y, &m, &md);
		assert(reminder_days(y, m, md) == d);
		if (d > -DAY0 && y <= 2200)
			assert(pim_date(y, (int)m, (int)md) == d + DAY0);
	}
	for (unsigned i = 0; i < sizeof(days) / sizeof(days[0]); i++)
		for (int repeat = ONCE; repeat <= YEARLY; repeat++)
			for (unsigned b = 0; b < sizeof(befores) / sizeof(befores[0]); b++)
				for (int minute = -1; minute < 1440; minute += 480) {
					struct event e = {.day = pim_date(days[i][0], days[i][1], days[i][2]),
					        .minute = (int16_t)minute, .repeat = (uint8_t)repeat};
					struct fw89_reminder r = {.day = e.day - DAY0, .minute = e.minute,
					        .before = (uint16_t)befores[b], .repeat = e.repeat};
					offset = b % 2 ? 180 : -300;
					for (int64_t at = 20400 * 1440; at < 21600 * 1440; at += 37 * 1440 + 311) {
						int32_t want_day = 0, day = 0;
						int64_t want = slow(&e, befores[b], at, &want_day);
						int64_t got = reminder_due(&r, at, zone, &day);
						if (got != want || (got >= 0 && day != want_day)) {
							printf("day %d repeat %d before %d minute %d after %lld: %lld, not %lld\n",
							        (int)r.day, repeat, befores[b], minute, (long long)at, (long long)got,
							        (long long)want);
							return 1;
						}
						checks++;
					}
				}
	/* Summer time begins on day 20900 at 01:00 UTC: 9:00 of the clock is an hour earlier. */
	offset = 60;
	change = 20900 * 1440 + 60;
	struct fw89_reminder r = {.day = 20000, .minute = -1, .repeat = FW89_REMINDER_DAILY};
	int32_t day;
	assert(reminder_due(&r, 20899 * 1440, zone, &day) == 20899 * 1440 + 480 && day == 20899);
	assert(reminder_due(&r, 20899 * 1440 + 480, zone, &day) == 20900 * 1440 + 420 && day == 20900);
	printf("test_reminder_time: %u checks OK\n", checks);
	return 0;
}
