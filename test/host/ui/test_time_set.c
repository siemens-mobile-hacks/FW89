/* SPDX-License-Identifier: MIT */
/* Setting the date and the time by hand (ui/sdk/sdk_ui.c). */
#undef NDEBUG
#include <fw89/system/clock.h>
#include <fw89/clock.h>
#include <assert.h>
#include <time.h>

time_t test_time(time_t *t);
#define time(p) test_time(p)
#include "../../../ui/sdk/sdk_ui.c"
#undef time
#include "../../../ui/sdk/alarm_time.h"

struct ui_test_cfg ui_test = {.clock_min = -1};
static int64_t set_to;
static struct ui_zone zone = {.min = 60};

int ui_zone_offset(int64_t utc_min) { return zone_offset(&zone, utc_min); }
int64_t ui_zone_utc(int64_t local_min) { return alarm_utc(local_min, ui_zone_offset); }

time_t test_time(time_t *t) {
	(void)t;
	return 1796736877; /* 2026-12-08 13:34:37 UTC */
}
void ui_now(int *h, int *m, int *wd, int *md, int *mo, int *y) {
	*h = 14, *m = 34, *wd = 2, *md = 8, *mo = 11, *y = 2026;
}
int ui_clock_set(const struct timespec *utc) {
	set_to = utc->tv_sec;
	return 0;
}
void ui_status_changed(void) {}

int main(void) {
	struct fw89_date_time t;
	fw89_clock_get(&t);
	t.day = 9;
	assert(!fw89_clock_set(&t) && set_to == 1796736877 + 86400);
	t.day = 8;
	t.minute = 40;
	assert(!fw89_clock_set(&t) && set_to == 1796736840 + 6 * 60);

	/* In Berlin: a time in another half of the year gets that half's offset. */
	zone.region = 4;
	assert(!strcmp(zones_id(zone.region), "berlin"));
	t = (struct fw89_date_time){.year = 2027, .month = 7, .day = 1, .hour = 14, .minute = 34};
	assert(!fw89_clock_set(&t) && set_to == 1814445240 + 37); /* 12:34 UTC */
	t.hour = 9;
	assert(!fw89_clock_set(&t) && set_to == 1814427240);
	/* 02:30 doesn't exist on 28 March 2027 and comes twice on 31 October. */
	t = (struct fw89_date_time){.year = 2027, .month = 3, .day = 28, .hour = 2, .minute = 30};
	assert(!fw89_clock_set(&t) && set_to == 1806197400);
	t = (struct fw89_date_time){.year = 2027, .month = 10, .day = 31, .hour = 2, .minute = 30};
	assert(!fw89_clock_set(&t) && set_to == 1824942600);

	/* A file on the card has its local time there: shown as that at any time of the year. */
	const struct {
		struct tm tm;
		time_t utc;
	} files[] = {
	        {{.tm_year = 126, .tm_mon = 0, .tm_mday = 15, .tm_hour = 12, .tm_sec = 58}, 1768474858},
	        {{.tm_year = 126, .tm_mon = 6, .tm_mday = 15, .tm_hour = 12, .tm_sec = 58}, 1784109658},
	};
	for (int summer = 0; summer < 2; summer++) {
		zone.min = summer ? 120 : 60;
		file_zone_set(&zone);
		for (int i = 0; i < 2; i++) {
			struct tm tm = files[i].tm;
			time_t local = timegm(&tm), utc = rtc_utc(local);
			struct fw89_date_time d;
			assert(utc == files[i].utc && rtc_local(utc) == local);
			assert(!fw89_local_time_from_unix((uint32_t)utc, &d) && d.hour == 12 && d.minute == 0 && d.day == 15);
		}
	}
	/* The network's offset instead of the region's, and a plain one. */
	file_zone_set(&(struct ui_zone){.min = 180, .region = 4, .away = true});
	assert(rtc_local(1784109658) == 1784109658 + 3 * 3600);
	file_zone_set(&(struct ui_zone){.min = -210});
	assert(rtc_utc(1784109658) == 1784109658 + 210 * 60);

	struct fw89_date_time l;
	assert(!fw89_local_time_from_unix(1814445240, &l));
	assert(l.year == 2027 && l.month == 7 && l.day == 1 && l.hour == 14 && l.minute == 34 && l.weekday == 4);
	assert(!fw89_local_time_from_unix(1796736840, &l) && l.hour == 14 && l.month == 12);
	return 0;
}
