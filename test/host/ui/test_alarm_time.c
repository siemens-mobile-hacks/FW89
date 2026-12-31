/* SPDX-License-Identifier: MIT */
/* When the alarms are due (ui/sdk/alarm_time.h). */
#include <stdio.h>

#include "alarm_time.h"

static int failures;

static void is(const char *what, int64_t got, int64_t want) {
	if (got == want)
		return;
	printf("%s: %lld, expected %lld\n", what, (long long)got, (long long)want);
	failures++;
}

/* 2026-12-21 is a Monday. */
#define MONDAY 20808
#define AT(day, h, m) (((int64_t)MONDAY + (day)) * ALARM_DAY + (h) * 60 + (m))

static int utc(int64_t at) {
	(void)at;
	return 0;
}

/* Summer time from 2026-03-29 to 2026-10-25, both Sundays: 20541 and 20751 days since 1970. */
static int berlin(int64_t at) {
	return at >= INT64_C(20541) * ALARM_DAY + 60 && at < INT64_C(20751) * ALARM_DAY + 60 ? 120 : 60;
}

/* From 2026-03-08 07:00 to 2026-11-01 06:00 UTC. */
static int new_york(int64_t at) {
	return at >= INT64_C(20520) * ALARM_DAY + 420 && at < INT64_C(20758) * ALARM_DAY + 360 ? -240 :
	                                                                                         -300;
}

#define DAY(d, h, m) ((int64_t)(d) * ALARM_DAY + (h) * 60 + (m))

static void summer_time(void) {
	struct alarm_entry a = {.minute = 7 * 60, .days = 0x7F, .on = true};
	is("Saturday, winter", alarm_due(&a, DAY(20540, 0, 0), berlin), DAY(20540, 6, 0));
	is("Sunday, summer", alarm_due(&a, DAY(20540, 6, 0), berlin), DAY(20541, 5, 0));
	is("Saturday, summer", alarm_due(&a, DAY(20750, 0, 0), berlin), DAY(20750, 5, 0));
	is("Sunday, winter", alarm_due(&a, DAY(20750, 5, 0), berlin), DAY(20751, 6, 0));

	/* 02:30 doesn't exist on that Sunday: half an hour after the change, 03:30. */
	a.minute = 150;
	is("skipped", alarm_due(&a, DAY(20541, 0, 0), berlin), DAY(20541, 1, 30));
	is("after the skipped one", alarm_due(&a, DAY(20541, 1, 30), berlin), DAY(20542, 0, 30));
	is("skipped, New York", alarm_due(&a, DAY(20520, 5, 0), new_york), DAY(20520, 7, 30));
	/* It exists twice in October: the first one, and that one only. */
	is("repeated", alarm_due(&a, DAY(20750, 12, 0), berlin), DAY(20751, 0, 30));
	is("the second is silent", alarm_due(&a, DAY(20751, 0, 30), berlin), DAY(20752, 1, 30));
	is("in between", alarm_due(&a, DAY(20751, 1, 10), berlin), DAY(20752, 1, 30));
	is("after both, New York", alarm_due(&a, DAY(20758, 5, 0), new_york), DAY(20758, 7, 30));
	a.minute = 90;
	is("repeated 01:30, New York", alarm_due(&a, DAY(20758, 4, 0), new_york), DAY(20758, 5, 30));

	/* The days are the local ones: Monday 00:30 in Berlin is Sunday in UTC. */
	a.minute = 30;
	a.days = 1;
	is("Monday past midnight", alarm_due(&a, DAY(MONDAY - 3, 12, 0), berlin),
	        DAY(MONDAY - 1, 23, 30));
	a.minute = 23 * 60;
	is("Monday evening, New York", alarm_due(&a, DAY(MONDAY, 12, 0), new_york),
	        DAY(MONDAY + 1, 4, 0));
}

int main(void) {
	summer_time();
	struct alarm_entry a = {.minute = 7 * 60, .on = true};
	is("Monday", alarm_weekday(MONDAY), 0);
	is("Sunday", alarm_weekday(MONDAY - 1), 6);
	is("once, today", alarm_due(&a, AT(0, 6, 59), utc), AT(0, 7, 0));
	is("once, at the minute", alarm_due(&a, AT(0, 7, 0), utc), AT(1, 7, 0));
	is("once, over midnight", alarm_due(&a, AT(0, 23, 59), utc), AT(1, 7, 0));
	a.days = 0x1F;
	is("workdays, Friday evening", alarm_due(&a, AT(4, 20, 0), utc), AT(7, 7, 0));
	a.days = 1;
	is("Mondays, just rang", alarm_due(&a, AT(0, 7, 0), utc), AT(7, 7, 0));
	a.days = 0x40;
	is("Sundays", alarm_due(&a, AT(0, 0, 0), utc), AT(6, 7, 0));
	a.on = false;
	is("off", alarm_due(&a, AT(0, 0, 0), utc), -1);
	struct alarm_entry list[] = {{.minute = 600, .on = true}, {.minute = 30, .on = true}, a};
	is("the first of them", alarm_first(list, 3, AT(0, 9, 0), utc), AT(0, 10, 0));
	is("the first tomorrow", alarm_first(list, 3, AT(0, 11, 0), utc), AT(1, 0, 30));
	is("none", alarm_first(list + 2, 1, AT(0, 0, 0), utc), -1);
	return failures != 0;
}
