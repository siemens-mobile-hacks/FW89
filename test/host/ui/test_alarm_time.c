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

int main(void) {
	struct fw89_alarm a = {.minute = 7 * 60, .on = true};
	is("Monday", alarm_weekday(MONDAY), 0);
	is("Sunday", alarm_weekday(MONDAY - 1), 6);
	is("once, today", alarm_due(&a, AT(0, 6, 59)), AT(0, 7, 0));
	is("once, at the minute", alarm_due(&a, AT(0, 7, 0)), AT(1, 7, 0));
	is("once, over midnight", alarm_due(&a, AT(0, 23, 59)), AT(1, 7, 0));
	a.days = 0x1F;
	is("workdays, Friday evening", alarm_due(&a, AT(4, 20, 0)), AT(7, 7, 0));
	a.days = 1;
	is("Mondays, just rang", alarm_due(&a, AT(0, 7, 0)), AT(7, 7, 0));
	a.days = 0x40;
	is("Sundays", alarm_due(&a, AT(0, 0, 0)), AT(6, 7, 0));
	a.on = false;
	is("off", alarm_due(&a, AT(0, 0, 0)), -1);
	struct fw89_alarm list[] = {{.minute = 600, .on = true}, {.minute = 30, .on = true}, a};
	is("the first of them", alarm_first(list, 3, AT(0, 9, 0)), AT(0, 10, 0));
	is("the first tomorrow", alarm_first(list, 3, AT(0, 11, 0)), AT(1, 0, 30));
	is("none", alarm_first(list + 2, 1, AT(0, 0, 0)), -1);
	return failures != 0;
}
