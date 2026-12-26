/* SPDX-License-Identifier: MIT */
#include "events.h"
#include <assert.h>

int main(void) {
	assert(pim_date(1900, 1, 1) == 0);
	assert(pim_date(1900, 2, 29) == PIM_NO_DATE);
	assert(pim_date(2100, 2, 29) == PIM_NO_DATE);
	assert(pim_weekday(pim_date(2026, 12, 6)) == 0);
	assert(pim_parse_date("20240229") == pim_parse_date("29.02.2024"));
	assert(pim_parse_date("29022024") == pim_parse_date("29.02.2024"));
	assert(pim_parse_date("20240230") == PIM_NO_DATE);
	assert(pim_parse_date("30022024") == PIM_NO_DATE);
	assert(pim_parse_date("2024022x") == PIM_NO_DATE);
	assert(pim_shift_month(pim_date(2024, 1, 31), 1) == pim_date(2024, 2, 29));
	assert(pim_shift_month(0, -1) == PIM_NO_DATE);
	for (int day = 0; day < year_start(2201); day++) {
		int y, m, d;
		pim_parts(day, &y, &m, &d);
		assert(pim_date(y, m, d) == day);
		char typed[40], stored[40];
		snprintf(typed, sizeof(typed), "%02d%02d%04d", d, m, y);
		snprintf(stored, sizeof(stored), "%04d%02d%02d", y, m, d);
		assert(pim_parse_date(typed) == day && pim_parse_date(stored) == day);
	}
	struct event e = {.day = pim_date(2024, 2, 29), .repeat = YEARLY};
	assert(occurs(&e, pim_date(2025, 2, 28)));
	assert(!occurs(&e, pim_date(2024, 2, 28)));
	e.repeat = MONTHLY;
	assert(!occurs(&e, pim_date(2025, 2, 28)));
	assert(occurs(&e, pim_date(2025, 3, 29)));
	e.repeat = WEEKLY;
	assert(occurs(&e, e.day + 14) && !occurs(&e, e.day + 13));
	e.repeat = DAILY;
	assert(occurs(&e, e.day + 1) && !occurs(&e, e.day - 1));
	assert(pim_date(1970, 1, 1) == 25567);
	e.repeat = ONCE;
	assert(occurs(&e, e.day) && !occurs(&e, e.day + 1));
	return 0;
}
