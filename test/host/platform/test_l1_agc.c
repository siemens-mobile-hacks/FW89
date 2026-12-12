/* SPDX-License-Identifier: MIT */
/*
 * platform/gsm-l1's receive calibration (l1_agc_cal.c): the block layouts on blocks built here,
 * the nominal fallback, the gain rule; with FW89_FULLFLASH_<BOARD> set (read only), the phone's own
 * EELITE 55/56/58/285 parse, and an empty channel climbs from the start-up gain to the highest
 * gain (range 2, PGA 45: R2 0x2D) within the stock's scan readings (T-S75-IDLE).
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>

#include "../lib/check.h"
#include "eelite.h"
#include "l1_agc.h"

static uint8_t b55[56], b56[648], b58[720], b285[88];

static void put16(uint8_t *p, int v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)((unsigned)v >> 8);
}

/* A band's channel record: two points, first and last ARFCN, corrections c0 and c1. */
static void record(int band, int range, int first, int last, int c0, int c1) {
	uint8_t *r = b56 + 24 + 156 * band + 52 * range;

	put16(r, 2);
	put16(r + 4, first);
	put16(r + 6, last);
	put16(r + 28, c0);
	put16(r + 30, c1);
}

static void build(void) {
	static const int FIRST[4] = {975, 512, 512, 128}, LAST[4] = {124, 885, 810, 251};

	memset(b55, 0, sizeof(b55));
	put16(b55, 1);
	put16(b55 + 14, 3);
	for (int b = 0; b < 4; b++) {
		put16(b55 + 24 + 8 * b, -80);    /* range 0 */
		put16(b55 + 24 + 8 * b + 2, -40); /* range 1 */
		put16(b55 + 24 + 8 * b + 4, 0);   /* range 2 */
		put16(b55 + 24 + 8 * b + 6, 100 + b);
	}
	memset(b56, 0, sizeof(b56));
	for (int b = 0; b < 4; b++)
		for (int r = 0; r < 3; r++)
			record(b, r, FIRST[b], LAST[b], 0, 16);
	memset(b58, 0, sizeof(b58));
	put16(b58, 1);
	b58[12 + 64 * 4 + 10] = (uint8_t)-3;
	memset(b285, 0, sizeof(b285));
	put16(b285, 1);
	put16(b285 + 10, 810);
	put16(b285 + 12, 3);
	for (int b = 0; b < 4; b++) {
		put16(b285 + 16 + 4 * b, 300);
		put16(b285 + 18 + 4 * b, 320);
		put16(b285 + 32 + 4 * b, 600);
		put16(b285 + 34 + 4 * b, 620);
	}
}

static void sources(struct l1_agc_src src[L1_AGC_BLOCKS]) {
	src[0] = (struct l1_agc_src){b55, sizeof(b55), 16, true};
	src[1] = (struct l1_agc_src){b56, sizeof(b56), 16, true};
	src[2] = (struct l1_agc_src){b58, sizeof(b58), 16, true};
	src[3] = (struct l1_agc_src){b285, sizeof(b285), 16, true};
}

static struct l1_agc_cal cal;

static void test_layouts(void) {
	struct l1_agc_src src[L1_AGC_BLOCKS];

	build();
	sources(src);
	CHECK_INT(l1_agc_parse(src, &cal), 0);
	CHECK(cal.ok);
	CHECK_INT(cal.monitor_ref, 10);
	CHECK_INT(cal.gain_x8[10], 160 - 3);
	CHECK_INT(cal.band[1].band_offset, 101);
	CHECK_INT(cal.band[1].range_offset[0], -80);
	CHECK_INT(cal.band[2].r2_enter, 620);
	/* E-GSM 975 is the GSM900 band's first point, ARFCN 124 its last: scan indices 125 and 124 */
	CHECK_INT(cal.corr[0][125], 0);
	CHECK_INT(cal.corr[0][124], 16);
	CHECK_INT(l1_agc_position_index(HAL_RF_GSM900, 0), 125);
	CHECK_INT(l1_agc_position_index(HAL_RF_GSM900, 49), 0);
	CHECK_INT(l1_agc_position_index(HAL_RF_DCS1800, 0), 174);
	CHECK_INT(l1_agc_position_index(HAL_RF_GSM850, 123), 970);
	/* DCS: 374 positions, 0..16 linearly, rounded down: position 187 is 8 */
	CHECK_INT(cal.corr[2][174 + 187], 8);

	/* power: gain_x8[15] + corr + range 1 offset + band offset + 2 * ref - 2 * level */
	int32_t p = l1_agc_power_x8(&cal, HAL_RF_DCS1800, 174, HAL_RF_GAIN(1, 15), 40);
	CHECK_INT(p, 240 + 0 - 40 + 101 + 20 - 80);
	CHECK_INT(l1_agc_rxlev(p), 63);
	CHECK_INT(l1_agc_rxlev(800), 10);
	CHECK_INT(l1_agc_rxlev(0), 63);
	CHECK_INT(l1_agc_rxlev(1000), 0);

	/* a reading at the reference keeps the step; one 8 dB weaker climbs by 4 steps */
	CHECK_INT(HAL_RF_GAIN_STEP(l1_agc_next(&cal, HAL_RF_DCS1800, 174, HAL_RF_GAIN(1, 15), 10)), 15);
	CHECK_INT(HAL_RF_GAIN_STEP(l1_agc_next(&cal, HAL_RF_DCS1800, 174, HAL_RF_GAIN(1, 15), 10 - 32)),
	          19);
}

static void test_bad_blocks(void) {
	struct l1_agc_src src[L1_AGC_BLOCKS];

	build();
	sources(src);
	src[1].version = 15;
	CHECK_INT(l1_agc_parse(src, &cal), -EINVAL);
	CHECK(!cal.ok);
	CHECK_INT(l1_agc_block_id[cal.bad_block], 56);
	CHECK_INT(cal.gain_x8[45], 720);
	/* nominal: the range never changes, the step follows 2 dB a step (25 dB weaker: 12 steps) */
	uint16_t s = l1_agc_next(&cal, HAL_RF_GSM900, 0, HAL_RF_GAIN(1, 15), -100);
	CHECK_INT(HAL_RF_GAIN_RANGE(s), 1);
	CHECK_INT(HAL_RF_GAIN_STEP(s), 27);

	sources(src);
	src[3].found = false;
	CHECK_INT(l1_agc_parse(src, &cal), -ENOENT);
	CHECK_INT(l1_agc_block_id[cal.bad_block], 285);

	build();
	sources(src);
	record(1, 2, 513, 885, 0, 0); /* not from the band's first channel */
	CHECK_INT(l1_agc_parse(src, &cal), -EINVAL);
	CHECK_INT(l1_agc_block_id[cal.bad_block], 56);

	build();
	sources(src);
	put16(b285 + 10, 799);
	CHECK_INT(l1_agc_parse(src, &cal), -EINVAL);
}

static void test_fullflash(void) {
	const char *path = getenv(FULLFLASH_VAR);

	if (!path || !*path) {
		printf("test_l1_agc: %s not set, the phone's own blocks skipped\n", FULLFLASH_VAR);
		return;
	}
	for (size_t i = 0; i < FW89_FLASH_REGION_COUNT; i++) {
		const struct fw89_board_region *r = &fw89_board_regions[i];
		struct l1_agc_src src[L1_AGC_BLOCKS];

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		uint8_t *region = malloc(r->size);
		FILE *f = fopen(path, "rb");

		CHECK(region && f);
		if (!region || !f)
			return;
		fseek(f, (long)(r->start - 0xA0000000u), SEEK_SET);
		CHECK_INT(fread(region, 1, r->size, f), r->size);
		fclose(f);
		for (unsigned int b = 0; b < L1_AGC_BLOCKS; b++) {
			struct eelite_block e;

			src[b] = (struct l1_agc_src){0};
			if (eelite_find(region, r->size, l1_agc_block_id[b], &e) == 0)
				src[b] = (struct l1_agc_src){e.data, e.size, e.version, true};
		}
		CHECK_INT(l1_agc_parse(src, &cal), 0);

		/* an empty channel (level 0) from the start-up gain: the highest gain within four
		 * readings, as the stock's scan reaches R2 0x2D */
		uint16_t s = HAL_RF_GAIN(1, 15);
		for (int n = 0; n < 4; n++)
			s = l1_agc_next(&cal, HAL_RF_DCS1800, 174 + 100, s, 0);
		CHECK_INT(HAL_RF_GAIN_RANGE(s), 2);
		CHECK_INT(HAL_RF_GAIN_STEP(s), 45);
		free(region);
		return;
	}
	CHECK(0);
}

int main(void) {
	test_layouts();
	test_bad_blocks();
	test_fullflash();
	return check_result("test_l1_agc");
}
