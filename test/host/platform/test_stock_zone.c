/* SPDX-License-Identifier: MIT */
/* The stock's time zone out of its EEPROM (platform/rtc/stock_zone.c), and from the phone's own dump
 * when FULLFLASH_VAR names one. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <platform/flashmap.h>

#include "../lib/check.h"
#include "eelite.h"
#include "platform/rtc.h"

static uint8_t block[16], block_version;
static uint32_t block_len;
static int block_ret;
static bool flash_held;

static int fake_read(const uint8_t *region, uint32_t size, uint32_t id, uint8_t *buf, uint32_t max,
        uint32_t *len, uint8_t *version) {
	(void)region;
	(void)size;
	CHECK_INT(id, 5353);
	CHECK(flash_held);
	if (block_ret < 0)
		return block_ret;
	if (block_len > max)
		return -ENOSPC;
	memcpy(buf, block, block_len);
	*len = block_len;
	*version = block_version;
	return 0;
}

bool flashmap_apps_hold(bool on) {
	CHECK(flash_held != on);
	flash_held = on;
	return true;
}

#define eefull_read fake_read
#include "../../../platform/rtc/stock_zone.c"
#undef eefull_read

static void check_dump(void) {
	const char *path = getenv(FULLFLASH_VAR);
	if (!path) {
		printf("no %s: the dump's block isn't read\n", FULLFLASH_VAR);
		return;
	}
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "EEFULL"))
			continue;
		uint8_t *region = malloc(r->size), data[CLOCK_SIZE], version;
		uint32_t len;
		FILE *f = fopen(path, "rb");
		CHECK(region && f);
		CHECK_INT(fseek(f, (long)(r->start - 0xA0000000u), SEEK_SET), 0);
		CHECK_INT(fread(region, 1, r->size, f), r->size);
		CHECK_INT(eefull_read(region, r->size, CLOCK_BLOCK, data, sizeof(data), &len, &version), 0);
		CHECK_INT(version, CLOCK_VERSION);
		CHECK_INT(len, CLOCK_SIZE);
		CHECK(data[REGION] <= 0x56);
		fclose(f);
		free(region);
	}
}

int main(void) {
	uint8_t region = 99;
	int8_t quarters = 99;
	block_len = 10;
	block_version = 1;
	block[3] = 0x27;
	CHECK_INT(rtc_stock_zone(&region, &quarters), 0);
	CHECK_INT(region, 0x27);
	CHECK_INT(quarters, 0);
	block[3] = 0x56;
	block[6] = 0xEC;
	CHECK_INT(rtc_stock_zone(&region, &quarters), 0);
	CHECK_INT(quarters, -20);
	block_version = 2;
	CHECK_INT(rtc_stock_zone(&region, &quarters), -EINVAL);
	block_version = 1;
	block_len = 9;
	CHECK_INT(rtc_stock_zone(&region, &quarters), -EINVAL);
	block_len = 11;
	CHECK_INT(rtc_stock_zone(&region, &quarters), -ENOSPC);
	block_ret = -ENOENT;
	CHECK_INT(rtc_stock_zone(&region, &quarters), -ENOENT);
	CHECK(!flash_held);
	check_dump();
	return check_result("test_stock_zone");
}
