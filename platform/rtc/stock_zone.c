/* SPDX-License-Identifier: MIT */
/* The time zone that the stock firmware was set to (doc/hw/alarm-stock.md, fact 22). */
#include <errno.h>
#include <string.h>

#include <board.h>

#include "eelite.h"
#include "eeprom_region.h"
#include "platform/rtc.h"

#define CLOCK_BLOCK   5353
#define CLOCK_VERSION 1
#define CLOCK_SIZE    10
#define REGION        3
#define QUARTERS      6

int rtc_stock_zone(uint8_t *region, int8_t *quarters) {
	const struct fw89_board *b = fw89_board();
	uint8_t buf[CLOCK_SIZE], version;
	uint32_t len;
	for (size_t i = 0; i < b->region_count; i++) {
		const struct fw89_board_region *r = &b->regions[i];
		if (strcmp(r->name, "EEFULL"))
			continue;
		const bool held = eeprom_hold();
		int ret = eeprom_release(held, eefull_read((const uint8_t *)(uintptr_t)r->start, r->size,
		                                       CLOCK_BLOCK, buf, sizeof(buf), &len, &version));
		if (ret < 0)
			return ret;
		if (version != CLOCK_VERSION || len != CLOCK_SIZE)
			return -EINVAL;
		*region = buf[REGION];
		*quarters = (int8_t)buf[QUARTERS];
		return 0;
	}
	return -ENOENT;
}
