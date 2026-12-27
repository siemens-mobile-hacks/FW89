/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD board temperature (doc/hw/sgold-s66-charging.md): block 67 version 0's channel 3 entry
 * and the stocks' NTC table, on synthetic data; with FW89_FULLFLASH_S66 or FW89_FULLFLASH_S65 set
 * (read only), the phone's own calibration and the table found in its firmware, checked by their
 * properties and against the stock's reading in the emulator. No value of either is written here.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <platform/power.h>

#include "../lib/check.h"
#include "eelite.h"

#define FLASH_BASE 0xA0000000ul
#define EELITE     0xFE0000ul

static void put16(uint8_t *p, unsigned int v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void test_synthetic(void) {
	uint8_t blk[20] = {0}, ntc[POWER_NTC_BYTES];
	struct power_temperature_cal cal;

	put16(blk + 12, 1012);
	put16(blk + 14, 0xFFF0);
	power_temperature_cal_parse_sgold(blk, sizeof(blk), 0, &cal);
	CHECK(cal.found && cal.gain == 1012 && cal.offset == 0xFFF0);
	put16(blk + 12, 101); /* below 200: tenfold, as every SGOLD stock takes it */
	power_temperature_cal_parse_sgold(blk, sizeof(blk), 0, &cal);
	CHECK(cal.found && cal.gain == 1010);
	put16(blk + 12, 200);
	power_temperature_cal_parse_sgold(blk, sizeof(blk), 0, &cal);
	CHECK(cal.found && cal.gain == 200);
	power_temperature_cal_parse_sgold(blk, sizeof(blk), 1, &cal);
	CHECK(!cal.found);
	power_temperature_cal_parse_sgold(blk, 16, 0, &cal);
	CHECK(!cal.found);
	put16(blk + 12, 0);
	power_temperature_cal_parse_sgold(blk, sizeof(blk), 0, &cal);
	CHECK(!cal.found);

	/* Shape: never rising, equal neighbours allowed, the last above 0; then the hash. */
	for (unsigned int i = 0; i < POWER_NTC_POINTS; i++)
		put16(ntc + 2 * i, 3900 - 30 * i);
	CHECK(!power_ntc_accepted_sgold(ntc));
	put16(ntc + 2 * 50, 3900 - 30 * 49);
	CHECK(!power_ntc_accepted_sgold(ntc));
	CHECK(!power_ntc_shape(ntc));
}

static uint8_t *read_all(const char *path, long *size) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	*size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *all = malloc((size_t)*size);
	if (all && fread(all, 1, (size_t)*size, f) != (size_t)*size) {
		free(all);
		all = NULL;
	}
	fclose(f);
	return all;
}

static void test_fullflash(const char *var) {
	const char *path = getenv(var);
	long size = 0;

	if (path == NULL || *path == '\0') {
		printf("%s not set: skipping the phone's own calibration\n", var);
		return;
	}
	uint8_t *all = read_all(path, &size);
	CHECK(all != NULL && size >= (long)(EELITE + 0x20000));
	if (all == NULL || size < (long)(EELITE + 0x20000)) {
		free(all);
		return;
	}
	struct eelite_block b;
	struct power_temperature_cal cal = {0};
	CHECK_INT(eelite_find(all + EELITE, 0x20000, 67, &b), 0);
	power_temperature_cal_parse_sgold(b.data, b.size, b.version, &cal);
	const uint8_t *ntc = NULL;
	for (long at = 0; at + (long)POWER_NTC_BYTES <= size && !ntc; at += 2)
		if (power_ntc_accepted_sgold(all + at))
			ntc = all + at;
	printf("%s: channel 3 calibration %d, NTC table at 0x%08lx\n", var, cal.found,
	        ntc ? FLASH_BASE + (unsigned long)(ntc - all) : 0ul);
	CHECK(cal.found);
	CHECK(ntc != NULL);
	if (cal.found && ntc) {
		/* Colder for a larger code over the range a board sees. */
		int last = 4000;
		for (int code = 0x400; code < 0xF00; code += 8) {
			int dk = power_temperature_dk(code, &cal, ntc);
			CHECK(dk <= last && dk >= 2430 && dk <= 3530);
			last = dk;
		}
		/* The emulator's 25 C input, normal and inverted, as the S66v34 stock converted it
		   (tmp trace 2026-12-18): the stock read T3 = 2978 there. */
		int room = power_temperature_dk(power_temperature_code(0x95D, 0x6A3), &cal, ntc);
		printf("%s: the emulator's 25 C input reads %d dK\n", var, room);
		CHECK(room > 2730 + 150 && room < 2730 + 350);
	}
	free(all);
}

int main(void) {
	test_synthetic();
	test_fullflash("FW89_FULLFLASH_S66");
	test_fullflash("FW89_FULLFLASH_S65");
	return check_result("test_sgold_temperature");
}
