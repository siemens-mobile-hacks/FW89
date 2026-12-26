/* SPDX-License-Identifier: MIT */
/* Setting the date and the time by hand (ui/sdk/sdk_ui.c). */
#undef NDEBUG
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
	struct fw89_datetime t;
	fw89_now(&t);
	t.mday = 9;
	assert(!fw89_time_set(&t) && set_to == 1796736877 + 86400);
	t.mday = 8;
	t.min = 40;
	assert(!fw89_time_set(&t) && set_to == 1796736840 + 6 * 60);

	/* In Berlin: a time in another half of the year gets that half's offset. */
	zone.region = 4;
	assert(!strcmp(zones_id(zone.region), "berlin"));
	t = (struct fw89_datetime){.year = 2027, .mon = 7, .mday = 1, .hour = 14, .min = 34};
	assert(!fw89_time_set(&t) && set_to == 1814445240 + 37); /* 12:34 UTC */
	t.hour = 9;
	assert(!fw89_time_set(&t) && set_to == 1814427240);
	/* 02:30 doesn't exist on 28 March 2027 and comes twice on 31 October. */
	t = (struct fw89_datetime){.year = 2027, .mon = 3, .mday = 28, .hour = 2, .min = 30};
	assert(!fw89_time_set(&t) && set_to == 1806197400);
	t = (struct fw89_datetime){.year = 2027, .mon = 10, .mday = 31, .hour = 2, .min = 30};
	assert(!fw89_time_set(&t) && set_to == 1824942600);

	struct fw89_datetime l;
	assert(!fw89_local_time(1814445240, &l));
	assert(l.year == 2027 && l.mon == 7 && l.mday == 1 && l.hour == 14 && l.min == 34 && l.wday == 4);
	assert(!fw89_local_time(1796736840, &l) && l.hour == 14 && l.mon == 12);
	return 0;
}
