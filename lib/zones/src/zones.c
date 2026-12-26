/* SPDX-License-Identifier: MIT */
#include <stdbool.h>
#include <stddef.h>

#include <zones/zones.h>

#include "table.h"

#define DAY 1440

static const struct zone *zone(unsigned region) {
	return region && region <= zones_table_count ? &zones_table[region - 1] : NULL;
}

/* Days since 1970 of the first of a month (Howard Hinnant, "days_from_civil"). */
static int64_t first_of(int64_t y, unsigned m) {
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int64_t year_of(int64_t minute) {
	int64_t day = minute / DAY - (minute % DAY < 0);
	int64_t y = 1970 + day / 366;
	while (first_of(y + 1, 1) <= day)
		y++;
	while (first_of(y, 1) > day)
		y--;
	return y;
}

static int64_t change_at(const struct change *c, int64_t year, int before) {
	int64_t first = first_of(year, c->month);
	int64_t next = c->month == 12 ? first_of(year + 1, 1) : first_of(year, c->month + 1u);
	int wday = (int)(((first + 4) % 7 + 7) % 7); /* 1 January 1970 was a Thursday */
	int64_t day = first + (c->wday - wday + 7) % 7 + (c->week - 1) * 7;
	while (day >= next)
		day -= 7;
	return day * DAY + c->minute - before;
}

unsigned zones_count(void) {
	return zones_table_count;
}

const char *zones_id(unsigned region) {
	const struct zone *z = zone(region);
	return z ? z->id : NULL;
}

int zones_offset(unsigned region, int64_t utc_min) {
	const struct zone *z = zone(region);
	if (!z)
		return 0;
	if (z->std == z->summer)
		return z->std;
	int64_t year = year_of(utc_min + z->std);
	int64_t start = change_at(&z->start, year, z->std);
	int64_t end = change_at(&z->end, year, z->summer);
	bool summer =
	        start < end ? utc_min >= start && utc_min < end : utc_min >= start || utc_min < end;
	return summer ? z->summer : z->std;
}

int64_t zones_next(unsigned region, int64_t utc_min) {
	const struct zone *z = zone(region);
	int64_t next = ZONES_NEVER;
	if (!z || z->std == z->summer)
		return next;
	int64_t year = year_of(utc_min + z->std);
	for (int64_t y = year; y <= year + 1; y++) {
		int64_t at[] = {change_at(&z->start, y, z->std), change_at(&z->end, y, z->summer)};
		for (int i = 0; i < 2; i++)
			if (at[i] > utc_min && at[i] < next)
				next = at[i];
	}
	return next;
}

/* By the offset, regions of the same one by their number. */
unsigned zones_eastward(unsigned n) {
	for (unsigned r = 1; r <= zones_table_count; r++) {
		unsigned before = 0;
		for (unsigned o = 1; o <= zones_table_count; o++)
			before += zones_table[o - 1].std < zones_table[r - 1].std ||
			          (zones_table[o - 1].std == zones_table[r - 1].std && o < r);
		if (before == n)
			return r;
	}
	return 0;
}
