/* SPDX-License-Identifier: MIT */
/*
 * What the Alarm app says of a saved alarm, "Rings in 8:00", is when ui/sdk/alarm_time.h rings it:
 * over the changes to summer time and back too.
 */
#include <fw89/clock.h>
#include <stdio.h>
#include <time.h>

#include "alarm_time.h"

static int failures;

#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failures++; \
		} \
	} while (0)

static time_t now_s;

static time_t test_time(time_t *t) {
	(void)t;
	return now_s;
}

#define time test_time
#include "alarm.c"
#undef time

/* Athens: summer time from 2027-03-28 to 2027-10-31, both Sundays, at 01:00 UTC. */
#define MARCH   INT64_C(20905)
#define OCTOBER INT64_C(21122)

static int athens(int64_t at) {
	return at >= MARCH * ALARM_DAY + 60 && at < OCTOBER * ALARM_DAY + 60 ? 180 : 120;
}

/* 2027-03-14 to 2027-11-07, behind UTC. */
static int new_york(int64_t at) {
	return at >= INT64_C(20891) * ALARM_DAY + 420 && at < INT64_C(21129) * ALARM_DAY + 360 ? -240 :
	                                                                                         -300;
}

static alarm_zone zone;

int fw89_local_time_from_unix(uint32_t when, struct fw89_date_time *t) {
	time_t at = (time_t)when + (time_t)zone(when / 60) * 60;
	struct tm tm;
	gmtime_r(&at, &tm);
	*t = (struct fw89_date_time){.year = tm.tm_year + 1900,
	        .month = tm.tm_mon + 1,
	        .day = tm.tm_mday,
	        .weekday = tm.tm_wday,
	        .hour = tm.tm_hour,
	        .minute = tm.tm_min};
	return 0;
}

void fw89_clock_get(struct fw89_date_time *t) {
	fw89_local_time_from_unix((uint32_t)now_s, t);
}

static void at(int64_t minute) {
	now_s = (time_t)(minute * 60 + 20);
}

static void sweep(int64_t change) {
	static const uint8_t days[] = {0, ALL_DAYS, WORKDAYS, WEEKEND, 1 << 6, 1};
	for (int64_t now = (change - 2) * ALARM_DAY; now < (change + 2) * ALARM_DAY; now += 7) {
		at(now);
		for (unsigned m = 0; m < ALARM_DAY; m += 10)
			for (unsigned d = 0; d < sizeof(days); d++) {
				struct fw89_alarm a = {.minute_of_day = (uint16_t)m, .days = days[d], .enabled = true};
				long want = (long)(alarm_due(&(struct alarm_entry){.minute = a.minute_of_day, .days = a.days, .on = a.enabled}, now, zone) - now), got = (long)rings_in(&a);
				if (got != want && failures++ < 10)
					printf("change %ld, now %+ld, %02u:%02u, days %02x: %ld, expected %ld\n",
					        (long)change, (long)(now - change * ALARM_DAY), m / 60, m % 60, days[d],
					        got, want);
			}
	}
}

int main(void) {
	struct fw89_alarm a = {.minute_of_day = 8 * 60, .enabled = true};
	zone = athens;
	at(MARCH * ALARM_DAY - 120); /* Saturday, midnight */
	CHECK(rings_in(&a) == 7 * 60);
	a.minute_of_day = 3 * 60 + 30; /* doesn't exist: 04:30 */
	CHECK(rings_in(&a) == 3 * 60 + 30);
	at(OCTOBER * ALARM_DAY - 180);
	CHECK(rings_in(&a) == 3 * 60 + 30); /* the first of two */
	a.minute_of_day = 8 * 60;
	CHECK(rings_in(&a) == 9 * 60);
	sweep(MARCH);
	sweep(OCTOBER);
	sweep(MARCH + 60);
	zone = new_york;
	sweep(20891);
	sweep(21129);
	printf("test_alarm_app: %s\n", failures ? "FAIL" : "ok");
	return failures != 0;
}
