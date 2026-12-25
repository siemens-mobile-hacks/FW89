/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdio.h>
#include <string.h>

/* Civil days since 1900-01-01 (Monday). No time_t, timezone or DST dependency. */
enum {
	PIM_NO_DATE = -1
};
static inline int year_start(int y) {
	int n = y - 1;
	return 365 * (y - 1900) + n / 4 - n / 100 + n / 400 - 460;
}
static inline int month_days(int y, int m) {
	static const unsigned char days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return days[m - 1] + (m == 2 && year_start(y + 1) - year_start(y) == 366);
}
static inline int pim_date(int y, int m, int d) {
	if (y < 1900 || y > 2200 || m < 1 || m > 12 || d < 1 || d > month_days(y, m))
		return PIM_NO_DATE;
	int day = year_start(y) + d - 1;
	for (int i = 1; i < m; i++)
		day += month_days(y, i);
	return day;
}
static inline void pim_parts(int day, int *y, int *m, int *d) {
	*y = 1900 + day / 365;
	while (year_start(*y) > day)
		(*y)--;
	day -= year_start(*y);
	*m = 1;
	while (day >= month_days(*y, *m)) {
		day -= month_days(*y, *m);
		(*m)++;
	}
	*d = day + 1;
}
static inline int pim_weekday(int day) {
	return (day + 1) % 7;
}
static inline int pim_shift_month(int day, int delta) {
	int y, m, d;
	pim_parts(day, &y, &m, &d);
	int index = y * 12 + m - 1 + delta;
	y = index / 12;
	m = index % 12 + 1;
	int max = month_days(y, m);
	return pim_date(y, m, d > max ? max : d);
}
/* DD.MM.YYYY, or eight digits: DDMMYYYY as it is typed, YYYYMMDD as it is stored. No date of one
   is a date of the other: its month would be 19 to 22. */
static inline int pim_parse_date(const char *s) {
	int y, m, d;
	if (strlen(s) == 8 && strspn(s, "0123456789") == 8) {
		sscanf(s, "%2d%2d%4d", &d, &m, &y);
		int day = pim_date(y, m, d);
		if (day != PIM_NO_DATE)
			return day;
		sscanf(s, "%4d%2d%2d", &y, &m, &d);
		return pim_date(y, m, d);
	}
	if (strlen(s) == 10 && s[2] == '.' && s[5] == '.' &&
	        sscanf(s, "%2d.%2d.%4d", &d, &m, &y) == 3 && strspn(s + 6, "0123456789") == 4)
		return pim_date(y, m, d);
	return PIM_NO_DATE;
}
