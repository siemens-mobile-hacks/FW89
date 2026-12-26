/* SPDX-License-Identifier: MIT */
/*
 * platform/gsm-l1's AFC start value (l1_afc_cal.c, doc/hw/gsm-l1-rf.md facts 27-31): the block
 * checks and the stock's arithmetic on blocks built here, against a 64-bit reference; with
 * FW89_FULLFLASH_<BOARD> set (read only), the phone's own EEFULL 5439 and 5437 (eefull_read) and
 * EELITE 306 parse, and the start value over -30..+80 C stays on the curve and matches the
 * reference; the AFC loop (l1_afc_track.c). No phone's calibration is kept here: a real EL71's is
 * read from FW89_AFC_PHONE_EL71 when set, and only three numbers of its log are.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>

#include "check.h"
#include "eelite.h"
#include "l1_afc.h"
#include "l1_timing.h"

static uint8_t model[L1_AFC_MODEL_SIZE], state[L1_AFC_STATE_SIZE], curve[L1_AFC_CURVE_SIZE];

static void put16(uint8_t *p, int v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)((unsigned)v >> 8);
}

static void put32(uint8_t *p, int32_t v) {
	put16(p, (int)(v & 0xFFFF));
	put16(p + 2, (int)((uint32_t)v >> 16));
}

static void build(void) {
	static const int PNM[5] = {0, 8000, 16000, 24000, 32767}, F[5] = {-1200, -600, 0, 600, 1100};

	memset(model, 0, sizeof(model));
	put32(model + 0x0C, 26000000);
	put16(model + 0x10, 250);
	put32(model + 0x24, 5000);
	put32(model + 0x28, -700);
	put32(model + 0x2C, -1500);
	put32(model + 0x30, 300);
	memset(state, 0, sizeof(state));
	state[0] = 1;
	put16(state + 0x3C, 0x4321);
	memset(curve, 0, sizeof(curve));
	put16(curve, 1);
	put16(curve + 0x12, 5);
	for (int i = 0; i < 5; i++) {
		put16(curve + 0x14 + 4 * i, PNM[i]);
		put16(curve + 0x16 + 4 * i, F[i]);
	}
}

static enum l1_afc_status parse(struct l1_afc_cal *cal) {
	struct l1_afc_src m = {model, sizeof(model), 1, true}, s = {state, sizeof(state), 1, true},
	                  c = {curve, sizeof(curve), 1, true};

	return l1_afc_parse(&m, &s, &c, cal);
}

/* The stock's evaluation written out in 64 bits (no wrap in the range tested). */
static int64_t tdiv(int64_t a, int64_t b) {
	return a / b; /* C truncates toward zero, as the stock's divisions */
}

static int64_t fdiv(int64_t a, int64_t b) {
	int64_t q = a / b;

	return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

static int32_t ref_model(const struct l1_afc_cal *cal, int dc) {
	int64_t t = tdiv(dc, 10);
	int64_t a = (int64_t)cal->c[3] * t * t * t;
	int64_t b = (int64_t)cal->c[2] * t * t + tdiv(a, 16);
	int64_t c = (int64_t)cal->c[1] * t + tdiv(b, 16);

	return (int32_t)-fdiv((cal->c[0] + tdiv(c, 8)) * cal->scale, 128);
}

static int ref_value(const struct l1_afc_cal *cal, int32_t f) {
	unsigned int last = cal->n - 1;

	if (f < cal->f64[0] * 64)
		return cal->pnm[0];
	if (f >= cal->f64[last] * 64)
		return cal->pnm[last];
	for (unsigned int i = 0; i < last; i++)
		if (f >= cal->f64[i] * 64 && f < cal->f64[i + 1] * 64)
			return (int)tdiv((int64_t)(f - cal->f64[i] * 64) * (cal->pnm[i + 1] - cal->pnm[i]) +
			                         (int64_t)(cal->f64[i + 1] - cal->f64[i]) * 64 * cal->pnm[i],
			        (int64_t)(cal->f64[i + 1] - cal->f64[i]) * 64);
	return -1;
}

static void test_synthetic(void) {
	struct l1_afc_cal cal;

	build();
	CHECK_INT(parse(&cal), L1_AFC_OK);
	CHECK_INT(cal.scale, 104);
	CHECK_INT(cal.ref_dc, 250);
	CHECK_INT(cal.n, 5);
	CHECK_INT(cal.mode, 0);
	for (int dc = -400; dc <= 900; dc++) {
		int32_t f = l1_afc_model(&cal, (int16_t)dc);

		CHECK_INT(f, ref_model(&cal, dc));
		CHECK_INT(l1_afc_value(&cal, f), ref_value(&cal, f));
	}
	/* -0.9 C counts as 0 C (the division truncates), -1.0 C doesn't */
	CHECK_INT(l1_afc_model(&cal, -9), l1_afc_model(&cal, 0));
	CHECK(l1_afc_model(&cal, -10) != l1_afc_model(&cal, 0));
	/* the curve's ends clamp; a point maps to its own value */
	CHECK_INT(l1_afc_value(&cal, -1200 * 64 - 1), 0);
	CHECK_INT(l1_afc_value(&cal, 1100 * 64), 32767);
	CHECK_INT(l1_afc_value(&cal, 600 * 64), 24000);
	CHECK_INT(l1_afc_value(&cal, -300 * 64), 12000);

	/* 5437: the fixed value in modes 2 and 3, the curve in 0 and 1; an inner version the
	 * stock resets is mode 0 */
	state[0x1A] = 2;
	CHECK_INT(parse(&cal), L1_AFC_OK);
	CHECK_INT(l1_afc_value(&cal, 0), 0x4321);
	state[0x1A] = 1;
	parse(&cal);
	CHECK_INT(l1_afc_value(&cal, 0), 16000);
	state[0x1A] = 3;
	state[0] = 2;
	parse(&cal);
	CHECK_INT(cal.mode, 0);

	struct l1_afc_src none = {0}, m = {model, sizeof(model), 1, true},
	                  c = {curve, sizeof(curve), 1, true};
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_OK);
	CHECK_INT(l1_afc_parse(&none, &none, &c, &cal), L1_AFC_NO_MODEL);
	CHECK_INT(l1_afc_parse(&m, &none, &none, &cal), L1_AFC_NO_CURVE);
	m.version = 2;
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_MODEL);
	m = (struct l1_afc_src){model, sizeof(model) - 1, 1, true};
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_MODEL);
	m.size = sizeof(model);
	put32(model + 0x0C, 0);
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_MODEL);
	build();
	struct l1_afc_src s = {state, sizeof(state) - 1, 1, true};
	CHECK_INT(l1_afc_parse(&m, &s, &c, &cal), L1_AFC_BAD_STATE);
	c.version = 0;
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_CURVE);
	c.version = 1;
	put16(curve + 0x12, 2); /* the stock wants at least three points */
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_CURVE);
	put16(curve + 0x12, 51);
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_CURVE);
	build();
	put16(curve + 0x16 + 8, -600); /* point 2's frequency equals point 1's */
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_CURVE);
	build();
	put16(curve + 0x14 + 8, 7000); /* point 2's value below point 1's */
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_BAD_CURVE);
	build();
	put16(curve + 0x16, 2000); /* the first frequency above the last */
	CHECK_INT(l1_afc_parse(&m, &none, &c, &cal), L1_AFC_FALLING);
}

static uint8_t *read_region(const char *path, const char *name, uint32_t *size) {
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];

		if (strcmp(r->name, name) != 0)
			continue;
		uint8_t *p = malloc(r->size);
		FILE *f = fopen(path, "rb");

		CHECK(p && f);
		if (!p || !f) {
			free(p);
			if (f)
				fclose(f);
			return NULL;
		}
		fseek(f, (long)(r->start - 0xA0000000u), SEEK_SET);
		CHECK_INT(fread(p, 1, r->size, f), r->size);
		fclose(f);
		*size = r->size;
		return p;
	}
	CHECK(0);
	return NULL;
}

static void test_fullflash(void) {
	const char *path = getenv(FULLFLASH_VAR);

	if (!path || !*path) {
		printf("test_l1_afc: %s not set, the phone's own blocks skipped\n", FULLFLASH_VAR);
		return;
	}
	uint32_t full_size = 0, lite_size = 0, len;
	uint8_t *full = read_region(path, "EEFULL", &full_size);
	uint8_t *lite = read_region(path, "EELITE", &lite_size);
	static uint8_t m[L1_AFC_MODEL_SIZE], s[L1_AFC_STATE_SIZE], small[8];
	uint8_t version;

	if (!full || !lite)
		goto out;
	struct l1_afc_src ms = {0}, ss = {0}, cs = {0};
	CHECK_INT(eefull_read(full, full_size, L1_AFC_MODEL_ID, m, sizeof(m), &len, &version), 0);
	ms = (struct l1_afc_src){m, len, version, true};
	CHECK_INT(len, L1_AFC_MODEL_SIZE);
	CHECK_INT(m[0x0C] | m[0x0D] << 8 | m[0x0E] << 16 | (uint32_t)m[0x0F] << 24, 26000000);
	CHECK_INT(eefull_read(full, full_size, L1_AFC_STATE_ID, s, sizeof(s), &len, &version), 0);
	ss = (struct l1_afc_src){s, len, version, true};
	CHECK_INT(eefull_read(full, full_size, L1_AFC_STATE_ID, small, sizeof(small), &len, &version),
	        -ENOSPC);
	CHECK_INT(eefull_read(full, full_size, 4999, s, sizeof(s), &len, &version), -ENOENT);

	struct eelite_block e;
	CHECK_INT(eelite_find(lite, lite_size, L1_AFC_CURVE_ID, &e), 0);
	cs = (struct l1_afc_src){e.data, e.size, e.version, true};

	struct l1_afc_cal cal;
	CHECK_INT(l1_afc_parse(&ms, &ss, &cs, &cal), L1_AFC_OK);
	CHECK_INT(cal.mode, 0);
	for (int dc = -300; dc <= 800; dc++) {
		int32_t f = l1_afc_model(&cal, (int16_t)dc);
		int v = l1_afc_value(&cal, f);

		CHECK_INT(f, ref_model(&cal, dc));
		CHECK_INT(v, ref_value(&cal, f));
		CHECK(v >= cal.pnm[0] && v <= cal.pnm[cal.n - 1]);
	}
	/* at room temperature the value lies inside the curve, not at an end */
	int v = l1_afc_value(&cal, l1_afc_model(&cal, 220));
	CHECK(v > cal.pnm[0] && v < cal.pnm[cal.n - 1]);
out:
	free(full);
	free(lite);
}

/*
 * The Bright 6PLA's sub-range (gsm-l1-rf-bright6pla.md facts 25-27), on blocks built here: the
 * step's two divisions, the blocks' checks, the offset, and the camp's watch (A0BA51AC): 510
 * updates before a move, the mean's 1/50 steps from the plain AFCVAL, below the window up, above
 * it down, the range's ends, the temperature's floor, camped only, one move per radio start.
 */
static uint8_t step307[L1_SUBRANGE_STEP_SIZE], range5436[L1_SUBRANGE_RANGE_SIZE];

static void build_subrange(void) {
	memset(step307, 0, sizeof(step307));
	put16(step307, 1);
	put16(step307 + 2, 900);
	put16(step307 + 4, 2000);
	put16(step307 + 6, 27000);
	put16(step307 + 8, -20);
	put16(step307 + 10, 60);
	memset(range5436, 0, sizeof(range5436));
	put16(range5436 + 0x0C, 10);
	put16(range5436 + 0x0E, 40);
	put16(range5436 + 0x10, 25);
	put16(range5436 + 0x12, 27);
}

static enum l1_subrange_status parse_subrange(struct l1_subrange_cal *sc) {
	struct l1_afc_src st = {step307, sizeof(step307), 1, true},
	                  rg = {range5436, sizeof(range5436), 1, true}, c = {curve, sizeof(curve), 1, true};

	return l1_subrange_parse(&st, &rg, &c, sc);
}

/* n updates with one AFCVAL; returns the sub-range after them (it starts at sub). */
static uint16_t run(struct l1_subrange_track *t, const struct l1_subrange_cal *sc, uint16_t sub,
        unsigned int n, uint16_t afcval, bool have_temp, int16_t dc) {
	for (unsigned int i = 0; i < n; i++)
		sub = l1_subrange_update(t, sc, sub, afcval, have_temp, dc);
	return sub;
}

static void test_subrange(void) {
	struct l1_subrange_cal sc;
	struct l1_subrange_track t;

	build();
	build_subrange();
	put32(curve + 0x0C, 26000000);
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_OK);
	/* 26 000 000 / 100 000 = 260; 260 x 64 x 900 / 10 000 = 1497 (1497.6 truncated) */
	CHECK_INT(sc.step, 1497);
	CHECK_INT(sc.low, 10);
	CHECK_INT(sc.high, 40);
	CHECK_INT(sc.calibrated, 25);
	CHECK_INT(sc.start, 27);
	CHECK_INT(sc.window_low, 2000);
	CHECK_INT(sc.window_high, 27000);
	CHECK_INT(sc.temp_low_dc, -200);
	CHECK_INT(l1_subrange_offset(&sc, 27), 2 * 1497);
	CHECK_INT(l1_subrange_offset(&sc, 25), 0);
	CHECK_INT(l1_subrange_offset(&sc, 10), -15 * 1497);
	/* the offset moves the curve's input: two sub-ranges up is 2994 more, past point 2 (0 Hz) */
	struct l1_afc_cal cal;
	CHECK_INT(parse(&cal), L1_AFC_OK);
	CHECK_INT(l1_afc_curve(&cal, 0 + l1_subrange_offset(&sc, 27)), ref_value(&cal, 2994));

	/* the blocks' checks */
	put16(step307 + 2, 0);
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_NO_STEP);
	build_subrange();
	put16(range5436 + 0x0E, 10); /* highest not above lowest */
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_NO_RANGE);
	build_subrange();
	put16(range5436 + 0x12, 41); /* start past the highest */
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_NO_RANGE);
	build_subrange();
	put16(range5436 + 0x10, 9); /* calibrated below the lowest */
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_NO_RANGE);
	build_subrange();
	struct l1_afc_src st = {step307, sizeof(step307), 1, true}, rg = {range5436, 19, 1, true},
	                  c = {curve, sizeof(curve), 1, true}, none = {0};
	CHECK_INT(l1_subrange_parse(&st, &rg, &c, &sc), L1_SUBRANGE_NO_RANGE);
	rg.size = sizeof(range5436);
	CHECK_INT(l1_subrange_parse(&st, &rg, &none, &sc), L1_SUBRANGE_NO_CURVE);
	st.version = 2;
	CHECK_INT(l1_subrange_parse(&st, &rg, &c, &sc), L1_SUBRANGE_NO_STEP);
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_OK);

	/* below the window (1000 < 2000): up after exactly 510 updates, then never again */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(t.mean, 1000);
	CHECK_INT(run(&t, &sc, 27, 509, 1000, true, 220), 27);
	CHECK_INT(t.age, 509);
	/* settled from the plain value: the truncated 1/50 stops 49 short, one below the AFCVAL */
	CHECK_INT(t.mean / 1024, 999);
	CHECK_INT(run(&t, &sc, 27, 1, 1000, true, 220), 28);
	CHECK(t.moved);
	CHECK_INT(t.age, 0);
	CHECK_INT(t.mean, 1000);
	CHECK_INT(run(&t, &sc, 28, 2000, 1000, true, 220), 28);
	/* the mean's first steps: from the plain value, 1/50 of the difference, truncated */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(run(&t, &sc, 27, 1, 1000, true, 220), 27);
	CHECK_INT(t.mean, 1000 + (1000 * 1024 - 1000) / 50);
	/* above the window: down */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 30000);
	CHECK_INT(run(&t, &sc, 27, 510, 30000, true, 220), 26);
	/* inside it: never */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 15000);
	CHECK_INT(run(&t, &sc, 27, 5000, 15000, true, 220), 27);
	/* at the range's ends: no room, no move, and no move the other way either */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(run(&t, &sc, 40, 600, 1000, true, 220), 40);
	CHECK(!t.moved);
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 30000);
	CHECK_INT(run(&t, &sc, 10, 600, 30000, true, 220), 10);
	/* no temperature yet, or below EELITE 307's floor: no move; at the floor: a move */
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(run(&t, &sc, 27, 600, 1000, false, 220), 27);
	CHECK_INT(run(&t, &sc, 27, 1, 1000, true, -201), 27);
	CHECK_INT(run(&t, &sc, 27, 1, 1000, true, -200), 28);
	/* not camped: the mean and the age run on, but nothing moves until a camp, which restarts
	 * them from the AFCVAL then */
	l1_subrange_reset(&t);
	CHECK_INT(run(&t, &sc, 27, 600, 1000, true, 220), 27);
	CHECK_INT(t.age, 510);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(t.age, 0);
	CHECK_INT(run(&t, &sc, 27, 509, 1000, true, 220), 27);
	l1_subrange_track_camp(&t, true, 5000); /* still camped: no restart */
	CHECK_INT(t.age, 509);
	l1_subrange_track_camp(&t, false, 1000);
	CHECK_INT(run(&t, &sc, 27, 100, 1000, true, 220), 27);
	l1_subrange_track_camp(&t, true, 1000);
	CHECK_INT(run(&t, &sc, 27, 510, 1000, true, 220), 28);
	/* a stock-like 307 (window 1911-27305) and 5436 at its calibrated sub-range: the offset is 0
	 * and an AFCVAL in the window moves nothing */
	put16(step307 + 4, 1911);
	put16(step307 + 6, 27305);
	put16(range5436 + 0x0C, 0);
	put16(range5436 + 0x0E, 63);
	put16(range5436 + 0x12, 25);
	CHECK_INT(parse_subrange(&sc), L1_SUBRANGE_OK);
	CHECK_INT(l1_subrange_offset(&sc, sc.start), 0);
	l1_subrange_reset(&t);
	l1_subrange_track_camp(&t, true, 0x261C);
	CHECK_INT(run(&t, &sc, 25, 5000, 0x261C, true, 220), 25);
}

#ifdef FULLFLASH_BRIGHT_VAR
/* The E71's own EELITE 306/307 and EEFULL 5436 (read only): they parse, the step is positive,
 * the start and calibrated sub-ranges lie in the range. */
static void test_subrange_fullflash(void) {
	const char *path = getenv(FULLFLASH_BRIGHT_VAR);

	if (!path || !*path) {
		printf("test_l1_afc: %s not set, the Bright's blocks skipped\n", FULLFLASH_BRIGHT_VAR);
		return;
	}
	uint32_t full_size = 0, lite_size = 0, len;
	uint8_t *full = read_region(path, "EEFULL", &full_size);
	uint8_t *lite = read_region(path, "EELITE", &lite_size);
	uint8_t r[L1_SUBRANGE_RANGE_SIZE], version;
	struct eelite_block e306, e307;
	struct l1_subrange_cal sc;

	if (!full || !lite)
		goto out;
	CHECK_INT(eelite_find(lite, lite_size, L1_AFC_CURVE_ID, &e306), 0);
	CHECK_INT(eelite_find(lite, lite_size, L1_SUBRANGE_STEP_ID, &e307), 0);
	CHECK_INT(eefull_read(full, full_size, L1_SUBRANGE_RANGE_ID, r, sizeof(r), &len, &version), 0);
	struct l1_afc_src c = {e306.data, e306.size, e306.version, true},
	                  st = {e307.data, e307.size, e307.version, true}, rg = {r, len, version, true};
	CHECK_INT(l1_subrange_parse(&st, &rg, &c, &sc), L1_SUBRANGE_OK);
	CHECK(sc.step > 0);
	CHECK(sc.window_low < sc.window_high);
	CHECK(sc.start >= sc.low && sc.start <= sc.high);
out:
	free(full);
	free(lite);
}
#endif

/*
 * The AFC loop (l1_afc_track.c, gsm-l1-rf.md facts 37-43): the divisor per band, the first steps
 * worked by hand from the stock's arithmetic, the sample rules, the gain schedule.
 */
static int32_t update_with(struct l1_afc_track *t, int16_t word, int16_t k) {
	l1_afc_track_sync(t, word);
	return l1_afc_track_update(t, k, k);
}

/*
 * The channel states (gsm-l1-rf.md facts 40, 41, 46): into class 1 F moves by -0x33 and the gain
 * set is 2; a dedicated channel's update without a block of quality >= 0x140 has no measurement;
 * back to the idle camp +0x33. Worked by hand from the stock's arithmetic.
 */
static void test_track_channel(void) {
	struct l1_afc_track t = {0};

	l1_afc_track_reset(&t, 1000);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	CHECK_INT(t.f, 1000);
	l1_afc_track_enter(&t, L1_AFC_TRACK_ACCESS, 0, 0, false);
	CHECK_INT(t.f, 1000 - 0x33);
	CHECK_INT(t.set, 2);
	CHECK_INT(t.index, 0);
	/* 100 * 64 * 36 / 2176 = 105 (index 1 after the first update), no integral at age 1. */
	l1_afc_track_burst(&t, 100, 0);
	CHECK_INT(l1_afc_track_update(&t, 51, t.k), 949 + 105);
	CHECK_INT(t.index, 1);
	l1_afc_track_enter(&t, L1_AFC_TRACK_DEDICATED, 0, 0, false);
	CHECK_INT(t.f, 1054);
	CHECK_INT(t.index, 1);
	/* Quality 0x13F: no measurement, F stays. */
	l1_afc_track_burst(&t, 100, 0x13F);
	CHECK_INT(l1_afc_track_update(&t, 51, t.k), 1054);
	CHECK_INT(t.x, 0);
	/* Quality 0x140, age 3: I = 100 * 64 * 51 / 51, r = I * 10 / 16 = 4000,
	 * (230400 + 4000) / 2176 = 107, 4000 mod 2176 left. */
	l1_afc_track_burst(&t, 100, 0x140);
	CHECK_INT(l1_afc_track_update(&t, 51, t.k), 1161);
	CHECK_INT(t.integral, 6400);
	CHECK_INT(t.rest, 1824);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	CHECK_INT(t.f, 1161 + 0x33);
	CHECK_INT(t.set, 1);
	CHECK_INT(t.integral, 0);
	CHECK_INT(t.age, 0);
	/* Callback 1 also takes a gain index above 2 back to 2. */
	l1_afc_track_enter(&t, L1_AFC_TRACK_DEDICATED, 0, 0, false);
	for (int i = 0; i < 40; i++) { /* index 1 after 1, 2 after 4, 3 after 20, 4 after 40 */
		l1_afc_track_burst(&t, 0, 0x200);
		l1_afc_track_update(&t, 51, 51);
	}
	CHECK_INT(t.index, 4);
	l1_afc_track_update(&t, 51, 51);
	CHECK_INT(t.index, 2);
	CHECK_INT(t.left, 15); /* loaded with index 2's 16 again */
}

static void traffic(struct l1_afc_track *t, int32_t f) {
	memset(t, 0, sizeof(*t));
	l1_afc_track_reset(t, f);
	l1_afc_track_enter(t, L1_AFC_TRACK_TRAFFIC, 0, 0, false);
}

/* A traffic channel (gsm-l1-rf.md fact 55), worked by hand; D is 2176. */
static void test_track_traffic(void) {
	struct l1_afc_track t;

	traffic(&t, 0);
	/* A burst that may not have been sent counts from quality 0x148 on, as good from 0x140. */
	l1_afc_track_burst_if_good(&t, 2000, 0x13F);
	CHECK(t.count == 0 && t.hq == 0);
	l1_afc_track_burst_if_good(&t, 2000, 0x147);
	CHECK(t.count == 0 && t.hq == 1);
	for (int i = 0; i < 9; i++)
		l1_afc_track_burst_if_good(&t, 100, 0x148);
	CHECK(!l1_afc_track_fast(&t));
	/* The tenth word: 100 * 2048 / 2176, and again after ten more. */
	l1_afc_track_burst(&t, 100, 0);
	CHECK(l1_afc_track_fast(&t));
	CHECK_INT(t.f, 94);
	CHECK(t.count == 0 && t.hq == 0 && t.integral == 0 && t.age == 0);
	CHECK(!l1_afc_track_fast(&t));
	for (int i = 0; i < 10; i++)
		l1_afc_track_burst(&t, -50, 0x200);
	CHECK(l1_afc_track_fast(&t));
	CHECK_INT(t.f, 94 - 47);
	/* The first update ends it, without an integral; so does no other state have it. */
	t.integral = 5000;
	l1_afc_track_burst(&t, 0, 0x200);
	l1_afc_track_update(&t, 52, 51);
	CHECK_INT(t.integral, 0);
	for (int i = 0; i < 10; i++)
		l1_afc_track_burst(&t, 100, 0x200);
	CHECK(!l1_afc_track_fast(&t));
	l1_afc_track_enter(&t, L1_AFC_TRACK_DEDICATED, 0, 0, false);
	CHECK(!t.fast);
	l1_afc_track_enter(&t, L1_AFC_TRACK_TRAFFIC, 0, 0, false);
	CHECK(t.fast);

	/* Without a good word: the drift predictor's q = -(52 * 5 * 5 * 1000) / 128 = -10156 moves F by
	 * q * 52 / 128 / 52 = -79 of a division by D, kept in the remainder. */
	traffic(&t, 0);
	t.slope = 1000;
	t.pcl = 0x20;
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.q, -10156);
	CHECK_INT(t.integral, -79);
	CHECK_INT(t.rest, -79);
	CHECK_INT(t.f, 0);
}

/* The packet channel's categories (callback 2), worked by hand. */
static void test_track_packet(void) {
	struct l1_afc_track t = {0};
	enum { WEAK = 400, GOOD = 501, OTHER = 0x490 };

	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_PACKET, 0, 0, false);
	/* Refused: at most 0x158, exactly 500, another kind up to 0x48F. */
	l1_afc_track_packet(&t, 2000, 0x158, 0);
	l1_afc_track_packet(&t, 2000, 500, 0);
	l1_afc_track_packet(&t, 2000, 0x48F, 3);
	CHECK(t.count == 0 && t.good.count == 0 && t.other.count == 0);
	CHECK(t.good.refused == 1 && t.other.refused == 1);
	l1_afc_track_enter(&t, L1_AFC_TRACK_PACKET, 0, 0, false);
	l1_afc_track_update(&t, 52, 52);
	/* More than four of the first two: their mean. */
	for (int i = 0; i < 3; i++)
		l1_afc_track_packet(&t, 100, WEAK, 0);
	for (int i = 0; i < 2; i++)
		l1_afc_track_packet(&t, 200, GOOD, 0);
	l1_afc_track_packet(&t, -2000, OTHER, 3);
	CHECK_INT(l1_afc_track_mean(&t), 140);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 140);
	CHECK_INT(t.samples, 5);
	/* Four in all, three of them good: the good ones' mean. */
	l1_afc_track_packet(&t, 1000, WEAK, 0);
	for (int i = 0; i < 3; i++)
		l1_afc_track_packet(&t, 50, GOOD, 0);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 50);
	/* Otherwise the other kind's, with at least 63 of 127 taken. */
	l1_afc_track_packet(&t, 1000, WEAK, 0);
	l1_afc_track_packet(&t, 3000, OTHER, 3);
	l1_afc_track_packet(&t, 0, 0x100, 3);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 2000);
	for (int i = 0; i < 60; i++) {
		for (int k = 0; k < 6; k++)
			l1_afc_track_packet(&t, 0, GOOD, 0);
		l1_afc_track_update(&t, 52, 52);
	}
	CHECK_INT(t.index, 4);
	l1_afc_track_packet(&t, 1000, WEAK, 0);
	l1_afc_track_packet(&t, 3000, OTHER, 3);
	l1_afc_track_packet(&t, 0, 0x100, 3);
	l1_afc_track_packet(&t, 0, 0x100, 3);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 0);
	CHECK_INT(t.index, 3);
}

/* The start value's learning (l1_afc_track.c, gsm-l1-rf.md fact 47), worked by hand. */
static void test_start(void) {
	struct l1_afc_start s;

	l1_afc_start_init(&s, 1000);
	for (int i = 0; i < 40; i++)
		CHECK_INT(l1_afc_start_search(&s, 0), 1000);
	/* The 41st search: 1/16 toward the model, the counter back by 4; then every 5th. */
	CHECK_INT(l1_afc_start_search(&s, 0), 1000 - 62);
	for (int i = 0; i < 4; i++)
		CHECK_INT(l1_afc_start_search(&s, 0), 938);
	CHECK_INT(l1_afc_start_search(&s, 0), 938 - 58);
	CHECK_INT(s.moves, 2);
	/* The camp: 30 updates of one high-quality block each move it a quarter toward their mean. */
	for (int i = 0; i < 29; i++)
		l1_afc_start_learn(&s, L1_AFC_TRACK_IDLE, 1, 1, 2000);
	CHECK_INT(s.f, 880);
	l1_afc_start_learn(&s, L1_AFC_TRACK_IDLE, 1, 1, 2000);
	CHECK_INT(s.f, 880 + 280);
	CHECK_INT(s.calls, 0);
	/* Two blocks, or one of low quality, start the 30 over. */
	for (int i = 0; i < 29; i++)
		l1_afc_start_learn(&s, L1_AFC_TRACK_ACCESS, 1, 1, 0);
	l1_afc_start_learn(&s, L1_AFC_TRACK_IDLE, 2, 2, 0);
	l1_afc_start_learn(&s, L1_AFC_TRACK_IDLE, 1, 1, 0);
	CHECK_INT(s.f, 1160);
	CHECK_INT(s.n, 1);
	/* A dedicated channel: three high-quality blocks, 1/16 toward the correction, truncated. */
	l1_afc_start_learn(&s, L1_AFC_TRACK_DEDICATED, 4, 2, 1320);
	CHECK_INT(s.f, 1160);
	l1_afc_start_learn(&s, L1_AFC_TRACK_DEDICATED, 4, 3, 1320);
	CHECK_INT(s.f, 1170);
	l1_afc_start_init(&s, 0);
	l1_afc_start_learn(&s, L1_AFC_TRACK_DEDICATED, 3, 3, -17);
	CHECK_INT(s.f, -1);
}

/* The idle downlink timing tracking (l1_timing.c, gsm-l1.md fact 26). */
static void test_timing(void) {
	struct l1_timing_track t;

	l1_timing_reset(&t);
	CHECK_INT(l1_timing_quality(0x4000), 0x1DDD);
	CHECK_INT(l1_timing_sample(&t, 0x140, 5), false);
	CHECK_INT(l1_timing_sample(&t, 0x141, -3), true);
	CHECK_INT(l1_timing_sample(&t, 0x141, -4), true);
	CHECK_INT(l1_timing_update(&t), -3);
	CHECK_INT(t.samples, 2);
	CHECK_INT(l1_timing_update(&t), 0);
	CHECK_INT(t.moves, 1);
	CHECK_INT(t.moved, -3);
	CHECK_INT(t.updates, 2);
}

/* A deterministic noise of +-n. */
static int noise(int n) {
	static uint32_t seed = 1;

	seed = seed * 1103515245u + 12345u;
	return (int)((seed >> 16) % (2u * (unsigned)n + 1u)) - n;
}

/* n bursts of a channel at an offset from the air; the ticks moved. */
static int channel_bursts(struct l1_timing_channel *c, int n, int *toa, int spread, uint16_t quality) {
	int moved = 0;

	for (int i = 0; i < n; i++) {
		l1_timing_channel_sample(c, quality, (int16_t)(*toa + noise(spread)));
		int move = l1_timing_channel_check(c);

		CHECK(move == 0 || move == 2 || move == -2);
		*toa -= move;
		moved += move;
	}
	return moved;
}

/* A channel's timing tracking (gsm-l1.md fact 27). */
static void test_channel_timing(void) {
	static const struct { uint8_t step; int bursts; } STEP[] = {
		{L1_TIMING_STEP_TRAFFIC, 312}, {L1_TIMING_STEP_DEDICATED, 35},
		{L1_TIMING_STEP_ACCESS, 20}, {L1_TIMING_STEP_PACKET, 312},
	};
	struct l1_timing_channel c;
	int toa;

	/* An offset either way moves the frame by two at each check, down to where the mean is
	 * under 4, and no further. */
	for (size_t i = 0; i < sizeof(STEP) / sizeof(STEP[0]); i++) {
		for (int sign = -1; sign <= 1; sign += 2) {
			l1_timing_channel_start(&c, STEP[i].step);
			toa = 9 * sign;
			CHECK_INT(channel_bursts(&c, STEP[i].bursts - 1, &toa, 0, 0x200), 0);
			CHECK_INT(channel_bursts(&c, 1, &toa, 0, 0x200), 2 * sign);
			CHECK_INT(channel_bursts(&c, 2 * STEP[i].bursts, &toa, 0, 0x200), 4 * sign);
			CHECK_INT(toa, 3 * sign);
			CHECK_INT(channel_bursts(&c, 20 * STEP[i].bursts, &toa, 0, 0x200), 0);
		}
	}

	/* Noise of up to 30 ticks round a right frame start hardly moves it, and nothing swings:
	 * thirty minutes of a call. */
	l1_timing_channel_start(&c, L1_TIMING_STEP_TRAFFIC);
	toa = 0;
	for (int i = 0; i < 1200; i++) {
		channel_bursts(&c, 312, &toa, 30, 0x200);
		CHECK(toa >= -6 && toa <= 6);
	}

	/* A phone going away at 200 km/h, a tick (138 m) in 2.5 s: the frame follows. */
	toa = 0;
	for (int i = 0; i < 400; i++) {
		toa++;
		channel_bursts(&c, 520, &toa, 10, 0x200);
		CHECK(toa <= 8);
	}

	/* Bad bursts say nothing. */
	l1_timing_channel_start(&c, L1_TIMING_STEP_TRAFFIC);
	toa = 500;
	CHECK_INT(channel_bursts(&c, 2000, &toa, 100, 0x140), 0);
	CHECK_INT(c.last, 0);

	/* A very large sum is looked at right away. */
	l1_timing_channel_start(&c, L1_TIMING_STEP_TRAFFIC);
	toa = 9000;
	CHECK_INT(channel_bursts(&c, 2, &toa, 0, 0x200), 0);
	CHECK_INT(channel_bursts(&c, 1, &toa, 0, 0x200), 2);
}

static void test_track_arith(void) {
	static const uint16_t DIV[4] = {2176, 4416, 4672, 2048};
	struct l1_afc_track t = {0};

	for (uint8_t band = 0; band < 4; band++) {
		l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, band, 0, false);
		CHECK_INT(t.div, DIV[band]);
	}
	/* The search: 48/64 of the word in the curve's unit, truncated: -990 * 64 * 48 / 2176. */
	memset(&t, 0, sizeof(t));
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	CHECK_INT(update_with(&t, -990, 52), -1397);
	CHECK_INT(t.index, 1);
	CHECK_INT(update_with(&t, 0, 52), -1397);
	CHECK_INT(t.index, 1);
	CHECK_INT(update_with(&t, 0, 52), -1397);
	CHECK_INT(t.index, 2);
	l1_afc_track_reset(&t, 6276);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	CHECK_INT(update_with(&t, 410, 52), 6276 + 578);
	CHECK_INT(t.index, 1);
	/* DCS1800: 410 * 64 * 48 / 4416 */
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 1, 0, false);
	CHECK_INT(update_with(&t, 410, 52), 285);

	/* The samples: a block's word clamped to 2000, a sync word not; the mean truncated; none, 0. */
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	l1_afc_track_burst(&t, 3000, 0);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 2000);
	l1_afc_track_burst(&t, -2500, 0);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, -2000);
	l1_afc_track_sync(&t, 2500);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 2500);
	l1_afc_track_sync(&t, -3);
	l1_afc_track_sync(&t, -4);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, -3);
	CHECK_INT(t.samples, 2);
	l1_afc_track_update(&t, 52, 52);
	CHECK_INT(t.x, 0);
	CHECK_INT(t.samples, 0);

	/* The idle camp: no integral for the first two updates, then (x * 64 * K / K) per update with
	 * (integral * g2 / 16) and what D left over: 10 * 64 * 36 / 2176 = 10 twice, then
	 * (23040 + 400) / 2176 = 10 and (23040 + 1200) / 2176 = 11. */
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	CHECK_INT(t.index, 0);
	CHECK_INT(update_with(&t, 10, 102), 10);
	CHECK_INT(update_with(&t, 10, 102), 20);
	CHECK_INT(update_with(&t, 10, 102), 30);
	CHECK_INT(t.integral, 640);
	CHECK_INT(t.rest, 400);
	CHECK_INT(update_with(&t, 10, 102), 41);
	CHECK_INT(t.rest, 1200);

	/* The schedule of set 1: index 1 after the first update, 2 after 6, 3 after 13, 4 after 23,
	 * 5 after 33, 6 after 65, and there it stays. */
	static const struct {
		int updates, index;
	} SCHED[] = {{1, 1}, {5, 1}, {6, 2}, {12, 2}, {13, 3}, {23, 4}, {33, 5}, {64, 5}, {65, 6},
	             {400, 6}};
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, true);
	for (int i = 1, s = 0; i <= 400; i++) {
		l1_afc_track_update(&t, 102, 102);
		if (i == SCHED[s].updates) {
			CHECK_INT(t.index, SCHED[s].index);
			s++;
		}
	}
	/* Three large measurements within 50 updates of the start take the index back to 2, after
	 * that back to 3 when it is above. */
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, true);
	for (int i = 0; i < 20; i++)
		l1_afc_track_update(&t, 102, 102);
	CHECK_INT(t.index, 3);
	update_with(&t, 70, 102);
	update_with(&t, 70, 102);
	CHECK_INT(t.index, 3);
	update_with(&t, 70, 102);
	CHECK_INT(t.index, 2);
	for (int i = 0; i < 300; i++)
		l1_afc_track_update(&t, 102, 102);
	CHECK_INT(t.index, 6);
	update_with(&t, 60, 102);
	update_with(&t, 60, 102);
	update_with(&t, 60, 102);
	CHECK_INT(t.index, 3);
	/* The same class again: the index capped at 14 - min(n, 9), or the last when that is above. */
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 9, false);
	CHECK_INT(t.index, 3);
	t.index = 6;
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 9, false);
	CHECK_INT(t.index, 5);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	CHECK_INT(t.index, 6);

	/* Word 0x90: fresh within +-0x3FFE and with a level word up to 0x96A or 0xFF80; taken. */
	CHECK(l1_afc_word_fresh(0x0000u, 0x0100u));
	CHECK(l1_afc_word_fresh(0x3FFEu, 0x096Au));
	CHECK(l1_afc_word_fresh(0xC002u, 0xFF80u));
	CHECK(!l1_afc_word_fresh(0x3FFFu, 0x0100u));
	CHECK(!l1_afc_word_fresh(0xC001u, 0x0100u));
	CHECK(!l1_afc_word_fresh(0x4000u, 0x0100u));
	CHECK(!l1_afc_word_fresh(0x7FFEu, 0x0100u));
	CHECK(!l1_afc_word_fresh(0x0000u, 0x096Bu));
	CHECK(!l1_afc_word_fresh(0x0000u, 0x8000u));
	CHECK_INT(l1_afc_word_taken(0xFFFEu), 0x7FFE);
	CHECK_INT(l1_afc_word_taken(0x0001u), 0x4001);
	CHECK(!l1_afc_word_fresh(l1_afc_word_taken(0x0005u), 0x0100u));
}

/* The carrier's error in Hz that the DSP reports when the correction is f and the crystal wants
 * f_true: one ppm is 1664 in the curve's unit (gsm-l1-rf.md fact 42). */
static int16_t word_of(int32_t f_true, int32_t f, int khz) {
	int64_t num = (int64_t)(f_true - f) * khz, den = 1664 * 1000;

	return (int16_t)(num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den));
}

/* From a phone's word at the start value (the E71's -990 at ARFCN 4, the EL71's 410 at 1018, and
 * the other bands), a search that accepts within its tries and a camp that settles and follows a
 * drift. */
static void test_track_converge(void) {
	static const struct {
		int word, khz;
		uint8_t band;
	} CASES[] = {{-990, 935800, 0}, {410, 933800, 0}, {-990, 1842600, 1}, {600, 1960000, 2},
	             {-500, 880000, 3}, {990, 959800, 0}};

	for (size_t c = 0; c < sizeof(CASES) / sizeof(CASES[0]); c++) {
		struct l1_afc_track t = {0};
		int32_t f_true = (int32_t)((int64_t)CASES[c].word * 1664 * 1000 / CASES[c].khz);
		int tries = 0;
		int16_t w;

		l1_afc_track_reset(&t, 0);
		l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, CASES[c].band, 0, false);
		do {
			w = word_of(f_true, t.f, CASES[c].khz);
			update_with(&t, w, 52);
			tries++;
		} while ((w > 0x167 || w < -0x167) && tries < 12);
		CHECK(tries <= 3);
		l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, CASES[c].band, 2, false);
		for (int i = 0; i < 200; i++) {
			w = word_of(f_true, t.f, CASES[c].khz);
			update_with(&t, w, 102);
			if (i >= 20)
				CHECK(w >= -2 && w <= 2);
		}
		CHECK(t.f - f_true >= -3 && t.f - f_true <= 3);
		/* A drift of 2 a paging period (about 0.4 ppm an hour): the integral follows it. */
		for (int i = 0; i < 400; i++) {
			f_true += 2;
			w = word_of(f_true, t.f, CASES[c].khz);
			update_with(&t, w, 102);
			if (i >= 200)
				CHECK(w >= -3 && w <= 3);
		}
		printf("test_l1_afc: track %d Hz on band %u: %d search updates, correction %ld for %ld\n",
		       CASES[c].word, CASES[c].band, tries, (long)t.f, (long)f_true);
	}
}

/*
 * A call and a packet transfer with a crystal that warms by 0.5 ppm a minute, bursts that are 40 Hz
 * off either way, and in a call half of them lost to fading: the correction goes to the carrier
 * within two seconds, stays within 20 Hz (45.010 asks for 0.1 ppm, 90 Hz) and doesn't swing, also
 * over ten seconds in which the network sends nothing but the SACCH.
 */
static void test_channel_converge(void) {
	static const uint8_t STATE[] = {L1_AFC_TRACK_TRAFFIC, L1_AFC_TRACK_PACKET};

	for (size_t c = 0; c < 2; c++) {
		struct l1_afc_track t = {0};
		int32_t f_true = 300; /* 162 Hz off at the start */
		int worst = 0;

		l1_afc_track_reset(&t, 0);
		l1_afc_track_enter(&t, STATE[c], 0, 0, false);
		for (int i = 0; i < 1300; i++) { /* 5 min */
			bool silent = i >= 600 && i < 643;

			for (int k = 0; k < 48; k++) {
				int16_t w = (int16_t)(word_of(f_true, t.f, 935800) + noise(40));

				if (STATE[c] == L1_AFC_TRACK_PACKET) {
					if (!silent)
						l1_afc_track_packet(&t, w, 0x300, 0);
					continue;
				}
				if (k % 12 == 0)
					l1_afc_track_burst(&t, w, 0x300);
				else if (silent || (k & 1))
					l1_afc_track_burst_if_good(&t, (int16_t)noise(2000), 0x100);
				else
					l1_afc_track_burst_if_good(&t, w, 0x300);
				(void)l1_afc_track_fast(&t);
			}
			l1_afc_track_update(&t, 52, 52);
			f_true += 3 + (i % 5 == 0); /* 832 a minute in 260 updates */
			int off = word_of(f_true, t.f, 935800);

			off = off < 0 ? -off : off;
			if (i >= 8 && off > worst)
				worst = off;
		}
		printf("test_l1_afc: channel state %02x: at most %d Hz off\n", STATE[c], worst);
		CHECK(worst <= 20);
	}
}

#ifdef PHONE_VAR
/*
 * A real EL71's log (FW89 adb349d, 2026-12-18): "afc start=d924 temperature=37.1C correction=6276"
 * and a refused FCCH of 410 on ARFCN 1018. With that phone's fullflash (PHONE_VAR, read only), its
 * model and curve give the same start, and the stock's first search step moves it as fact 44 says.
 */
static void test_track_phone(void) {
	const char *path = getenv(PHONE_VAR);

	if (!path || !*path) {
		printf("test_l1_afc: %s not set, the logged phone skipped\n", PHONE_VAR);
		return;
	}
	uint32_t full_size = 0, lite_size = 0, len;
	uint8_t *full = read_region(path, "EEFULL", &full_size);
	uint8_t *lite = read_region(path, "EELITE", &lite_size);
	static uint8_t m[L1_AFC_MODEL_SIZE], s[L1_AFC_STATE_SIZE];
	uint8_t version;
	struct eelite_block e;
	struct l1_afc_cal cal;

	if (!full || !lite)
		goto out;
	CHECK_INT(eefull_read(full, full_size, L1_AFC_MODEL_ID, m, sizeof(m), &len, &version), 0);
	struct l1_afc_src ms = {m, len, version, true};
	CHECK_INT(eefull_read(full, full_size, L1_AFC_STATE_ID, s, sizeof(s), &len, &version), 0);
	struct l1_afc_src ss = {s, len, version, true};
	CHECK_INT(eelite_find(lite, lite_size, L1_AFC_CURVE_ID, &e), 0);
	struct l1_afc_src cs = {e.data, e.size, e.version, true};
	CHECK_INT(l1_afc_parse(&ms, &ss, &cs, &cal), L1_AFC_OK);

	int32_t f = l1_afc_model(&cal, 371);

	CHECK_INT(f, 6276);
	CHECK_INT(l1_afc_value(&cal, f) | 0x8000u, 0xD924);

	struct l1_afc_track t = {0};

	l1_afc_track_reset(&t, f);
	l1_afc_track_enter(&t, L1_AFC_TRACK_SEARCH, 0, 0, false);
	int32_t moved = update_with(&t, 410, 52);

	CHECK_INT(moved, 6854);
	printf("test_l1_afc: logged phone start %04x, after a word of 410 %04x (correction %ld; the "
	       "former guess's %04x)\n", l1_afc_value(&cal, f) | 0x8000u,
	       l1_afc_value(&cal, moved) | 0x8000u, (long)moved, l1_afc_value(&cal, f + 410) | 0x8000u);
out:
	free(full);
	free(lite);
}
#endif


/* The learning (l1_afc_learn.c, gsm-l1-rf.md facts 48-49): the rings, the flags, the level
 * variability, a sample's sums worked by hand, and the write with a fake EEPROM. */
static uint8_t fake_ee[L1_AFC_MODEL_SIZE];
static uint8_t fake_version = 1;
static uint32_t fake_size = L1_AFC_MODEL_SIZE;
static int fake_writes, fake_write_err;
static bool fake_corrupt;

static int fake_read(uint32_t id, uint8_t *buf, uint32_t max, uint32_t *len, uint8_t *version) {
	if (id != L1_AFC_MODEL_ID || max < fake_size)
		return -ENOENT;
	memcpy(buf, fake_ee, fake_size);
	*len = fake_size;
	*version = fake_version;
	return 0;
}

static int fake_write(uint32_t id, uint32_t offset, const uint8_t *data, uint32_t len) {
	fake_writes++;
	if (fake_write_err)
		return fake_write_err;
	if (id != L1_AFC_MODEL_ID || offset + len > sizeof(fake_ee))
		return -EINVAL;
	memcpy(fake_ee + offset, data, len);
	if (fake_corrupt)
		fake_ee[0x50] ^= 1;
	return 0;
}

static void steady_rings(struct l1_afc_learn *l, int32_t f) {
	for (int i = 0; i < 64; i++)
		l1_afc_learn_after(l, f);
}

static void test_learn(void) {
	struct l1_afc_learn l;

	build();
	put16(model + 0x46, 230);
	model[0x35] = 3;
	put16(model + 0x44, 7);
	l1_afc_learn_init(&l, 250, model, sizeof(model));
	CHECK_INT(l.last_dc, 230);
	CHECK_INT(l.var, 900);

	/* The model's flags: bit 0 for 0xA7-0x1A7, bit 2 beyond 7 from the last sample's dc. */
	l1_afc_learn_model(&l, 237, -500);
	CHECK_INT(l.flags & 7, 1);
	l1_afc_learn_model(&l, 238, -500);
	CHECK_INT(l.flags & 7, 5);
	l1_afc_learn_model(&l, 0xA6, -500);
	CHECK_INT(l.flags & 7, 4);
	l1_afc_learn_model(&l, 0x1A7, -500);
	CHECK_INT(l.flags & 7, 5);

	/* State entries. */
	l1_afc_learn_enter(&l, L1_AFC_TRACK_SEARCH);
	CHECK_INT(l.holdoff, 0xB34);
	CHECK_INT(l.flags & 0x200, 0);
	l.holdoff = 0x100;
	l1_afc_learn_enter(&l, L1_AFC_TRACK_IDLE);
	CHECK_INT(l.flags & 0x200, 0x200);
	CHECK_INT(l.steady, 4);
	CHECK_INT(l.holdoff, 0xB34);
	l1_afc_learn_enter(&l, L1_AFC_TRACK_DEDICATED);
	CHECK_INT(l.flags & 0x200, 0);
	CHECK_INT(l.holdoff, 0x2F9D);
	l1_afc_learn_enter(&l, L1_AFC_TRACK_IDLE);
	CHECK_INT(l.holdoff, 0x2F9D);

	/* The rings: c = (F + 8) >> 4, d = |F 4 updates ago - F|; full after 16 updates. */
	l1_afc_learn_enter(&l, L1_AFC_TRACK_SEARCH);
	l1_afc_learn_enter(&l, L1_AFC_TRACK_IDLE);
	l1_afc_learn_after(&l, -824);
	CHECK_INT(l.c_sum, -51);
	CHECK_INT(l.d_sum, 824);
	for (int i = 0; i < 14; i++)
		l1_afc_learn_after(&l, -824);
	CHECK_INT(l.flags & 0x400, 0);
	l1_afc_learn_after(&l, -824);
	CHECK_INT(l.flags & 0x400, 0x400);
	CHECK_INT(l.c_sum, -204);
	CHECK_INT(l.d_sum, 824 * 4); /* the first 4 against the cleared F slots */
	l1_afc_learn_after(&l, 200000); /* clamped to 8000 */
	CHECK_INT(l.c[(l.c_i + 3) & 3], 8000);
	steady_rings(&l, -824);
	CHECK_INT(l.d_sum, 0);
	CHECK_INT(l.c_sum, -204);
	CHECK_INT(l.steady, 0);

	/* The level variability: 1/32 down to 200 when steady, 1/4 up after a jump. */
	l1_afc_learn_agc_enter(&l);
	for (int i = 0; i < 60; i++)
		l1_afc_learn_level(&l, 960);
	CHECK_INT(l.var, 200);
	l1_afc_learn_level(&l, 973); /* 16 x 13 > 200 */
	CHECK_INT(l.var, 250);
	l1_afc_learn_level(&l, 985); /* 16 x 12 <= 250 */
	CHECK_INT(l.var, 243);

	/* A sample: every condition held, the hold-off spent. */
	l.var = 200;
	l.holdoff = 0x56;
	CHECK(!l1_afc_learn_update(&l, 0, 0x56 * 16));
	CHECK_INT(l.holdoff, 0);
	l1_afc_learn_model(&l, 300, -500);
	CHECK(!l1_afc_learn_update(&l, 26, 102));
	CHECK_INT(l.cond, 0x7BD);
	l.failed = 0xFFFF;
	CHECK(!l1_afc_learn_update(&l, 0, 102));
	CHECK_INT(l.cond, 0x6FD);
	l.failed = 0;
	CHECK(l1_afc_learn_update(&l, -25, 102));
	/* dt = 300 - 250 = 50, dev = (-204 / 4) x 16 - (-500) = -316 */
	CHECK_INT(l.rec[1], 4);
	CHECK_INT(l.rec[2] | l.rec[3] << 8, 50);
	CHECK_INT((int32_t)(l.rec[4] | l.rec[5] << 8 | l.rec[6] << 16 | (uint32_t)l.rec[7] << 24), -316);
	CHECK_INT((int32_t)(l.rec[8] | l.rec[9] << 8 | l.rec[10] << 16 | (uint32_t)l.rec[11] << 24), 2500);
	CHECK_INT((int32_t)(l.rec[12] | l.rec[13] << 8 | l.rec[14] << 16 | (uint32_t)l.rec[15] << 24),
	        -15800);
	CHECK_INT(l.rec[0x12] | l.rec[0x13] << 8, 300);
	CHECK_INT(l.last_dc, 300);
	CHECK_INT(l.flags & 4, 0);
	CHECK(!l1_afc_learn_update(&l, 0, 102)); /* the same dc: bit 2 clear */
	/* The 16th sample: the sums cleared, the fit counted. */
	for (int i = 0; i < 12; i++) {
		l1_afc_learn_model(&l, (int16_t)(l.last_dc + (i & 1 ? 8 : -8)), -500);
		CHECK(l1_afc_learn_update(&l, 0, 102));
	}
	CHECK_INT(l.rec[1], 0);
	CHECK_INT(l.rec[2] | l.rec[3] << 8, 0);
	CHECK_INT(l.rec[0x10] | l.rec[0x11] << 8, 8);
	CHECK_INT(l.samples, 13);

	/* The write: the stored block checked, 16 bytes written, read back. */
	static const struct l1_afc_learn_io io = {fake_read, fake_write};
	uint8_t prev[L1_AFC_LEARN_LEN], rec[L1_AFC_LEARN_LEN];

	memcpy(fake_ee, model, sizeof(model));
	memcpy(prev, model + L1_AFC_LEARN_AT, sizeof(prev));
	memcpy(rec, l.rec, sizeof(rec));
	fake_writes = 0;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), 0);
	CHECK_INT(fake_writes, 1);
	CHECK(memcmp(fake_ee + L1_AFC_LEARN_AT, rec, sizeof(rec)) == 0);
	CHECK(memcmp(fake_ee, model, L1_AFC_LEARN_AT) == 0);
	CHECK(memcmp(fake_ee + 0x44, model + 0x44, L1_AFC_MODEL_SIZE - 0x44) == 0);
	/* Stored sums other than the last written ones: refused, nothing written. */
	rec[0] ^= 0x10;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EINVAL);
	CHECK_INT(fake_writes, 1);
	memcpy(prev, fake_ee + L1_AFC_LEARN_AT, sizeof(prev));
	/* Another byte of the block changed (a coefficient): refused. */
	fake_ee[0x24] ^= 1;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EINVAL);
	fake_ee[0x24] ^= 1;
	fake_version = 2;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EINVAL);
	fake_version = 1;
	fake_size = 0x50;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EINVAL);
	fake_size = L1_AFC_MODEL_SIZE;
	CHECK_INT(fake_writes, 1);
	fake_write_err = -ENOSPC;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -ENOSPC);
	fake_write_err = 0;
	fake_corrupt = true;
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EIO);
	fake_corrupt = false;
	/* After a write that didn't read back, the block no longer matches: every save refused. */
	memcpy(prev, rec, sizeof(prev));
	CHECK_INT(l1_afc_learn_save(&io, model, prev, rec), -EINVAL);
}


/* The drift predictor (fact 51): the model's slope and q's steps, worked by hand. */
static void test_predict(void) {
	struct l1_afc_cal cal;
	struct l1_afc_track t;

	build();
	CHECK_INT(parse(&cal), L1_AFC_OK);
	CHECK_INT(l1_afc_slope(&cal, 250), -199);
	CHECK_INT(l1_afc_slope(&cal, -255), 395);

	memset(&t, 0, sizeof(t));
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	t.slope = 10;
	t.pcl = 0x20; /* none: the default factor 5 */
	l1_afc_track_update(&t, 102, 102);
	CHECK_INT(t.q, 199); /* 102 x 5 x 5 x 10 / 128, step {4, 1, 5} */
	for (int i = 0; i < 3; i++)
		l1_afc_track_update(&t, 102, 102);
	CHECK_INT(t.q_step, 1);
	CHECK_INT(t.q, 3718); /* + (102 x 5 x 270 x 10 / 128 - 199) / 3 */
	memset(&t, 0, sizeof(t));
	l1_afc_track_reset(&t, 0);
	l1_afc_track_enter(&t, L1_AFC_TRACK_IDLE, 0, 2, false);
	t.slope = 10;
	t.pcl = 0; /* the strongest level: factor 0x66 */
	l1_afc_track_update(&t, 102, 102);
	CHECK_INT(t.q, 4064);
	/* A channel's state doesn't run it, and a change of class clears it. */
	l1_afc_track_enter(&t, L1_AFC_TRACK_DEDICATED, 0, 2, false);
	CHECK_INT(t.q, 0);
	CHECK_INT(t.q_step, 0);
}

int main(void) {
	test_synthetic();
	test_fullflash();
	test_track_arith();
	test_track_channel();
	test_track_traffic();
	test_track_packet();
	test_timing();
	test_channel_timing();
	test_start();
	test_learn();
	test_predict();
	test_track_converge();
	test_channel_converge();
#ifdef PHONE_VAR
	test_track_phone();
#endif
	test_subrange();
#ifdef FULLFLASH_BRIGHT_VAR
	test_subrange_fullflash();
#endif
	return check_result("test_l1_afc");
}
