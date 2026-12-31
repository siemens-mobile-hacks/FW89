/* SPDX-License-Identifier: MIT */
/*
 * What the stock firmware left of its alarm clock and its time zone, for FW89's first start
 * (doc/hw/alarm-stock.md, facts 8 and 22). Only read, never written.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "alarm_time.h"

#include "ui/zone.h"

#define STOCK_ALARM_FILE "/cache/system/alarmclock.pd"

struct stock_alarm {
	struct alarm_entry alarm;
	int snooze; /* minutes */
	bool auto_snooze;
};

/* From the file's text. False when it is something else, or an alarm that nobody ever set. */
bool stock_alarm_parse(const char *text, struct stock_alarm *out);
bool stock_alarm_read(const char *path, struct stock_alarm *out);
/* The stock's region with its shift set by hand (quarter hours): a region of lib/zones where one
   has the same summer time, else the stock's offset without any. False for the region of a phone
   that was never asked for one (0), which is not a place anybody chose. */
bool stock_zone(unsigned region, int quarters, struct ui_zone *out);
