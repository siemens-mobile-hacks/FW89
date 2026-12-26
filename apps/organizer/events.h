/* SPDX-License-Identifier: MIT */
#pragma once
#include "date.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	ONCE,
	DAILY,
	WEEKLY,
	MONTHLY,
	YEARLY
};
struct event {
	int32_t day;
	int16_t minute; /* -1 for all day */
	uint8_t repeat;
	char title[97];
	int16_t remind; /* minutes earlier, -1 for no reminder; all day: from 1440 on the day before */
	uint16_t zero;
};
enum {
	EVENT_V1 = 104, /* the records of events-v1 end before remind */
	REMIND = 15     /* a new event's, as on the stock */
};
_Static_assert(sizeof(struct event) == 108, "events-v2 record size");
_Static_assert(offsetof(struct event, remind) == EVENT_V1, "events-v1 record size");

static inline bool occurs(const struct event *event, int day) {
	if (day <= event->day)
		return day == event->day;
	switch (event->repeat) {
		case DAILY:
			return true;
		case WEEKLY:
			return (day - event->day) % 7 == 0;
		case MONTHLY:
		case YEARLY: {
			int y, m, d, sy, sm, sd;
			pim_parts(day, &y, &m, &d);
			pim_parts(event->day, &sy, &sm, &sd);
			if (event->repeat == MONTHLY)
				return d == sd;
			return sm == m &&
			       (d == sd || (m == 2 && sd == 29 && d == 28 && month_days(y, m) == 28));
		}
		default:
			return false;
	}
}
