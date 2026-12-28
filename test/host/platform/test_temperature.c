/* SPDX-License-Identifier: MIT */
/*
 * The board temperature (doc/hw/battery.md facts 28-35): block 67's type 3 entry, the ADC offset,
 * the stock's NTC search on a synthetic table, and the ramp's temperature state. With
 * FW89_FULLFLASH_<BOARD> set (read only): the phone's own block 67 and 15 and the stock's NTC
 * table found in its firmware, checked by their properties; no value is written down here.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <platform/power.h>

#include "../lib/check.h"
#include "eelite.h"
#include "l1_txpwr.h"

#define BLOCK_67 67u
#define BLOCK_15 15u

enum l1hw_rf_tx_layout l1hw_rf_tx_layout(void) {
	return L1HW_RF_TX_EL71;
}

static void put16(uint8_t *p, unsigned int v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void test_parse(void) {
	uint8_t blk[0x50] = {0};
	struct power_temperature_cal cal;
	const uint8_t types[] = {0, 3, 2, 3};

	blk[6] = 4;
	blk[9] = 1;
	for (unsigned int i = 0, at = 0x20; i < 4; i++, at += 8) {
		blk[at] = types[i];
		put16(blk + at + 2, 4);
		put16(blk + at + 4, 1000 + i);
		put16(blk + at + 6, 0xFFE0u + i);
	}
	power_temperature_cal_parse(blk, sizeof(blk), 1, &cal);
	CHECK(cal.found);
	CHECK_INT(cal.gain, 1003); /* the last type 3 entry, as the stock */
	CHECK_INT(cal.offset, 0xFFE3);
	power_temperature_cal_parse(blk, sizeof(blk), 0, &cal);
	CHECK(!cal.found);
	put16(blk + 0x3C, 0xFFFF);
	power_temperature_cal_parse(blk, sizeof(blk), 1, &cal);
	CHECK(!cal.found);
	power_temperature_cal_parse(blk, 0x30, 1, &cal); /* cut in the second type 3 entry */
	CHECK(cal.found);
	CHECK_INT(cal.gain, 1001);
}

static void test_code(void) {
	CHECK_INT(power_temperature_code(0x9BA, 0x646), 0x9BA); /* the emulator's default input */
	CHECK_INT(power_temperature_code(0x9BB, 0x646), 0x9BB);
	CHECK_INT(power_temperature_code(0x900, 0x720), 0x900 - 0x10);
	CHECK_INT(power_temperature_code(0xF1A, 0xF1A), 0xEFC); /* offset clamped to +30 */
	CHECK_INT(power_temperature_code(0x100, 0x100), 0x100 + 30);
}

static uint8_t synthetic[POWER_NTC_BYTES];

static int t(unsigned int i) {
	return 3700 - 28 * (int)i;
}

static void test_ntc(void) {
	struct power_temperature_cal unity = {.found = true, .gain = 1000, .offset = 0};

	for (unsigned int i = 0; i < POWER_NTC_POINTS; i++)
		put16(synthetic + 2 * i, (unsigned int)t(i));
	CHECK(power_ntc_shape(synthetic));
	CHECK(!power_ntc_accepted(synthetic));

	/* The expected values follow the stock's search (fact 33), modelled separately. */
	CHECK_INT(power_temperature_dk(t(0), &unity, synthetic), 2430);
	CHECK_INT(power_temperature_dk(t(0) + 1, &unity, synthetic), 2430);
	CHECK_INT(power_temperature_dk(t(0) - 1, &unity, synthetic), 2430);
	CHECK_INT(power_temperature_dk(t(1) + 3, &unity, synthetic), 2438);
	CHECK_INT(power_temperature_dk(t(5), &unity, synthetic), 2480);
	CHECK_INT(power_temperature_dk(t(5) - 14, &unity, synthetic), 2485);
	CHECK_INT(power_temperature_dk(t(5) - 27, &unity, synthetic), 2489);
	CHECK_INT(power_temperature_dk(t(50) - 1, &unity, synthetic), 2930);
	CHECK_INT(power_temperature_dk(t(108), &unity, synthetic), 3520); /* no interpolation there */
	CHECK_INT(power_temperature_dk(t(108) - 5, &unity, synthetic), 3520);
	CHECK_INT(power_temperature_dk(t(109), &unity, synthetic), 3520);
	CHECK_INT(power_temperature_dk(t(109) - 1, &unity, synthetic), 3530);

	/* gain * code / 1000 - offset, taken modulo 2^16 as a signed value. */
	struct power_temperature_cal neg = {.found = true, .gain = 1000, .offset = 0xFFE2};
	CHECK_INT(power_temperature_dk(t(5) - 30, &neg, synthetic), 2480);

	put16(synthetic + 20, (unsigned int)t(9));
	CHECK(!power_ntc_shape(synthetic));
}

/* The ramp's state from a fresh monitor and from each state, by block 15's thresholds (fact 34). */
static void check_states(const uint16_t thr[3]) {
	for (int dk = 2430; dk <= 3530; dk += 5) {
		unsigned int fresh = L1_TXPWR_STATE(l1_txpwr_monitor(0, dk, thr));
		unsigned int want = dk < thr[0] ? 0u : dk < thr[1] ? 1u : 2u;

		/* Within a step of a threshold a fresh monitor may land on either side (fact 34). */
		if (abs(dk - thr[0]) <= thr[2] || abs(dk - thr[1]) <= thr[2])
			continue;
		if (fresh != want) {
			printf("dk %d: state %u, want %u\n", dk, fresh, want);
			failures++;
			return;
		}
	}
	/* Falling back from 2 and 1: the state stays until one step below the threshold. */
	CHECK_INT(l1_txpwr_monitor(2, thr[1] - thr[2] + 1, thr), 2);
	CHECK_INT(l1_txpwr_monitor(2, thr[1] - thr[2] - 1, thr), 1);
	CHECK_INT(l1_txpwr_monitor(1, thr[0] - thr[2] + 1, thr), 1);
	CHECK_INT(l1_txpwr_monitor(1, thr[0] - thr[2] - 1, thr), 0);
}

static uint8_t *read_all(FILE *f, long *size) {
	fseek(f, 0, SEEK_END);
	*size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *all = malloc((size_t)*size);
	if (all && fread(all, 1, (size_t)*size, f) != (size_t)*size) {
		free(all);
		return NULL;
	}
	return all;
}

static void test_fullflash(const char *var) {
	const char *path = getenv(var);
	struct eelite_block b;
	struct power_temperature_cal cal = {0};
	uint16_t thr[3] = {0};
	const uint8_t *ntc = NULL;
	long size;

	if (path == NULL || *path == '\0') {
		printf("%s not set: skipping the phone's own calibration\n", var);
		return;
	}
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	uint8_t *all = read_all(f, &size);
	fclose(f);
	CHECK(all != NULL);
	if (all == NULL)
		return;

	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		const uint8_t *region = all + (r->start - FW89_FLASH_BASE);

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		CHECK_INT(eelite_find(region, r->size, BLOCK_67, &b), 0);
		power_temperature_cal_parse(b.data, b.size, b.version, &cal);
		CHECK_INT(eelite_find(region, r->size, BLOCK_15, &b), 0);
		CHECK_INT(b.size, 12);
		for (unsigned int k = 0; k < 3; k++)
			thr[k] = (uint16_t)(b.data[2 * k] | b.data[2 * k + 1] << 8);
	}
	/* The table where the stock firmware keeps it, as a RAM boot searches for it. */
	for (long at = 0; at + (long)POWER_NTC_BYTES <= size && !ntc; at += 2)
		if (power_ntc_accepted(all + at))
			ntc = all + at;
	printf("%s: type 3 found %d, NTC table at 0x%08lx\n", var, cal.found,
	        ntc ? (unsigned long)(FW89_FLASH_BASE + (ntc - all)) : 0ul);
	CHECK(cal.found);
	CHECK(ntc != NULL);
	/* Input parity with the stock EL71v45 (battery.md fact 33): the table the stock reads. */
	if (fw89_board()->phone == FW89_PHONE_EL71 && ntc)
		CHECK_INT(FW89_FLASH_BASE + (unsigned long)(ntc - all), 0xA01DDDCCul);
	CHECK(thr[1] > thr[0] && (unsigned int)(thr[1] - thr[0]) > 2u * thr[2]);
	if (!cal.found || !ntc)
		goto out;

	/* The stale code the stock reads in the emulator: the table's cold end (fact 36). */
	CHECK_INT(power_temperature_dk(power_temperature_code(0xF1A, 0xF1A), &cal, ntc), 2430);
	/* Colder for a larger code over the whole range; a room temperature at the emulator's default
	 * input (fact 36). */
	int last = 4000;
	for (int code = 0x400; code < 0xF00; code += 8) {
		int dk = power_temperature_dk(code, &cal, ntc);
		CHECK(dk <= last && dk >= 2430 && dk <= 3530);
		last = dk;
	}
	int room = power_temperature_dk(power_temperature_code(0x9BA, 0x646), &cal, ntc);
	printf("%s: the emulator's default input reads %d.%d C\n", var, (room - 2730) / 10,
	        (room - 2730) % 10);
	CHECK(room > 2730 + 150 && room < 2730 + 300);
	check_states(thr);
	CHECK_INT(L1_TXPWR_STATE(l1_txpwr_monitor(0, room, thr)), room < (int)thr[0] ? 0 : 1);
out:
	free(all);
}

int main(void) {
	test_parse();
	test_code();
	test_ntc();
	test_fullflash(FULLFLASH_VAR);
	return check_result("test_temperature");
}
