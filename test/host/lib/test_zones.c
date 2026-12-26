/* SPDX-License-Identifier: MIT */
/*
 * lib/zones: some times by hand, then every change up to 2060 as "ID MINUTE BEFORE AFTER" lines
 * for test_zones.py, which compares them with Python's zoneinfo.
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <zones/zones.h>

#define DAY       INT64_C(1440)
#define Y2026     (20454 * DAY) /* 1 January 2026, 00:00 UTC */
#define UNTIL     (Y2026 + 34 * 366 * DAY)

static unsigned region(const char *id) {
	for (unsigned r = 1; r <= zones_count(); r++)
		if (!strcmp(zones_id(r), id))
			return r;
	assert(!"a region with that id");
	return 0;
}

int main(void) {
	unsigned berlin = region("berlin"), sydney = region("sydney"), tokyo = region("tokyo");
	/* 29 March 2026 01:00 UTC and 25 October. */
	int64_t spring = Y2026 + 87 * DAY + 60, autumn = Y2026 + 297 * DAY + 60;
	assert(zones_offset(berlin, spring - 1) == 60 && zones_offset(berlin, spring) == 120);
	assert(zones_offset(berlin, autumn - 1) == 120 && zones_offset(berlin, autumn) == 60);
	assert(zones_next(berlin, spring - 1) == spring && zones_next(berlin, spring) == autumn);
	/* Summer over the new year. */
	assert(zones_offset(sydney, Y2026) == 660 && zones_offset(sydney, Y2026 + 180 * DAY) == 600);
	assert(zones_offset(tokyo, Y2026) == 540 && zones_next(tokyo, Y2026) == ZONES_NEVER);
	/* No region, and one from a newer firmware. */
	assert(zones_offset(0, Y2026) == 0 && !zones_id(0) && zones_next(0, 0) == ZONES_NEVER);
	assert(zones_offset(zones_count() + 1, Y2026) == 0 && !zones_id(zones_count() + 1));
	/* The settings keep these numbers. */
	assert(region("utc") == 1 && berlin == 4 && region("pago_pago") == 23);
	assert(region("kiritimati") == 83 && zones_count() == 83);
	bool seen[256] = {false};
	int last = -1440;
	for (unsigned n = 0; n < zones_count(); n++) {
		unsigned r = zones_eastward(n);
		/* The offset without summer time is the smaller one of the year. */
		int a = zones_offset(r, Y2026), b = zones_offset(r, Y2026 + 180 * DAY);
		assert(r && !seen[r] && (a < b ? a : b) >= last);
		seen[r] = true;
		last = a < b ? a : b;
	}
	assert(!zones_eastward(zones_count()));

	for (unsigned r = 1; r <= zones_count(); r++) {
		printf("%s %lld 0 %d\n", zones_id(r), (long long)Y2026, zones_offset(r, Y2026));
		for (int64_t t = zones_next(r, Y2026); t < UNTIL; t = zones_next(r, t))
			printf("%s %lld %d %d\n", zones_id(r), (long long)t, zones_offset(r, t - 1),
			        zones_offset(r, t));
	}
	return 0;
}
