/* SPDX-License-Identifier: MIT */
/* The stock's alarm and time zone, as FW89 reads them (ui/sdk/stock_clock.c). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <zones/zones.h>

#include "stock_clock.h"

/* As doc/hw/alarm-stock.md, fact 8, describes the file. */
static const char *file(const char *active, const char *time, const char *days, const char *again) {
	static char text[256];
	snprintf(text, sizeof(text),
	        "000025:T:alarm_time=%s\r\n000021:T:days_in_use=%s\r\n000019:T:snooze_time=540\r\n"
	        "000015:T:auto_snooze=%s\r\n000016:T:alarm_active=%s\r\n",
	        time, days, again, active);
	return text;
}

static void check_alarm(void) {
	struct stock_alarm s;
	assert(stock_alarm_parse(file("1", "25260", "1111100", "1"), &s));
	assert(s.alarm.on && s.alarm.minute == 7 * 60 + 1 && s.alarm.days == 0x1F && !s.alarm.label[0]);
	assert(s.snooze == 9 && s.auto_snooze);
	assert(stock_alarm_parse(file("1", "0", "0000001", "0"), &s));
	assert(s.alarm.minute == 0 && s.alarm.days == 0x40 && !s.auto_snooze);
	/* Off, but somebody set it. */
	assert(stock_alarm_parse(file("0", "25200", "1111111", "0"), &s) && !s.alarm.on);
	/* The factory's. */
	assert(!stock_alarm_parse(file("0", "43200", "1111111", "0"), &s));
	assert(stock_alarm_parse(file("1", "43200", "1111111", "0"), &s));

	assert(!stock_alarm_parse("", &s));
	assert(!stock_alarm_parse(file("2", "25200", "1111111", "0"), &s));
	assert(!stock_alarm_parse(file("1", "86400", "1111111", "0"), &s));
	assert(!stock_alarm_parse(file("1", "-60", "1111111", "0"), &s));
	assert(!stock_alarm_parse(file("1", "25200", "111", "0"), &s));
	assert(!stock_alarm_parse(file("1", "25200x", "1111111", "0"), &s));
	assert(!stock_alarm_parse("000025:T:alarm_time=25200\r\n000021:T:days_in_use=", &s));
	assert(!stock_alarm_read("/nonexistent/alarmclock.pd", &s));
}

static bool is(unsigned region, int quarters, const char *id, int min) {
	struct ui_zone z;
	return stock_zone(region, quarters, &z) && z.min == min && !z.away &&
	       (id ? z.region && !strcmp(zones_id(z.region), id) : !z.region);
}

static void check_zone(void) {
	struct ui_zone z;
	assert(is(0x23, 0, "berlin", 0));
	assert(is(0x27, 0, "athens", 0));
	assert(is(0x2D, 0, "moscow", 0));
	assert(is(0x20, 0, "london", 0));
	/* Without summer time in the stock, or with rules that hold nowhere now. */
	assert(is(0x21, 0, NULL, 0) && is(0x39, 0, NULL, 330) && is(0x3B, 0, NULL, 360));
	assert(is(1, 0, NULL, -600) && is(0x55, 0, NULL, 840));
	/* By hand, and what the stock takes as GMT. */
	assert(is(0x56, 22, NULL, 330) && is(0x56, -20, NULL, -300));
	assert(is(0x57, 5, NULL, 0) && is(0xFF, 0, NULL, 0));
	assert(!stock_zone(0, 0, &z) && !stock_zone(0x56, 100, &z));

	/* Each region that is named has the offset that the stock had. */
	for (unsigned r = 1; r <= 0x55; r++) {
		assert(stock_zone(r, 0, &z));
		assert(!z.region || zones_id(z.region));
	}
}

int main(void) {
	check_alarm();
	check_zone();
	return 0;
}
