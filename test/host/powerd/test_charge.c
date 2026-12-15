/* SPDX-License-Identifier: MIT */
/*
 * powerd's charging state machine (services/powerd/src/charge.c; doc/hw/charging.md facts
 * 28-48, D98) on simulated readings: the three regulator paths and their full conditions, the
 * pulse timing, the start, the restart, the temperature window and its hysteresis, system OK,
 * FW89's stricter faults (stale readings, the guard in every state, latched PMIC events), the
 * timeout and its stretch, USB and phones that may not charge; and platform's current codes and
 * CHARGE_CONTROL bits (facts 15, 16, 48).
 */
#include <stdint.h>
#include <stdio.h>

#include "../lib/check.h"
#include "core.h"

#define ROOM_DK 2980 /* 25 C on the board, 22 C for the battery: no correction */
#define COLD_DK 2830 /* 15 C on the board: correction 2 * 100 / 10 = 20 mV */
#define HOT_DK  3150 /* 42 C on the board: correction 5 * 20 / 10 = 10 mV */

static uint32_t now;

static struct charge_in in(int dk, bool busy) {
	return (struct charge_in){.temp_ok = true, .dk = dk, .busy = busy, .q = CHARGE_Q_MAX};
}

static bool tick_in(struct charge *c, int mv, struct charge_in i) {
	now += CHARGE_TICK_MS;
	charge_reading(c, mv, CHARGE_REST_NONE);
	return charge_tick(c, &i, now);
}

static bool tick(struct charge *c, int mv, int dk) {
	return tick_in(c, mv, in(dk, false));
}

static void plugged(struct charge *c) {
	charge_init(c);
	CHECK(charge_present(c, POWER_CHARGER_CHARGER, true));
	CHECK_INT(c->state, POWERD_CHARGE_WAIT);
	CHECK_INT(charge_output(c, now), 0);
}

static void test_pulsed(void) {
	struct charge c;
	plugged(&c);
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	CHECK_INT(c.ceiling, CHARGE_NO_LIMIT);
	CHECK_INT(c.duty, CHARGE_DUTY_START); /* 3700 >= 3600 */
	CHECK_INT(c.current, 0);              /* no current until the first step */
	CHECK_INT(charge_output(&c, now), 0);
	/* e = 3700 - 4200 = -500: not below -500, so +20. */
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK_INT(c.duty, 40);
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	CHECK_INT(power_charge_code(c.current), 5);
	/* 97 ms on, then off for (10000 / 40 - 100) ms in whole ticks: 32 ticks = 147 ms. */
	uint32_t t0 = c.pulse_t0;
	CHECK_INT(charge_off_ms(40), 147);
	CHECK_INT(charge_output(&c, t0 + 2 * 244), CHARGE_NO_LIMIT);
	CHECK_INT(charge_next_ms(&c, t0 + 2 * 244), 97);
	CHECK_INT(charge_output(&c, t0 + 2 * 244 + 96), CHARGE_NO_LIMIT);
	CHECK_INT(charge_output(&c, t0 + 2 * 244 + 97), 0);
	CHECK_INT(charge_next_ms(&c, t0 + 2 * 244 + 97), 147);
	CHECK(!tick(&c, 3699, ROOM_DK)); /* e = -501: duty 100, the current unchanged */
	CHECK_INT(c.duty, 100);
	/* Duty 100: no off period (fact 55), the current stays on. */
	CHECK(charge_continuous(&c));
	CHECK_INT(charge_output(&c, c.pulse_t0 + 1000 + 97), CHARGE_NO_LIMIT);
	CHECK_INT(charge_next_ms(&c, c.pulse_t0 + 1000 + 97), UINT32_MAX);
	/* e in -60..9: lowered by e / 3; at or above 10 by e. */
	tick(&c, 4170, ROOM_DK); /* e = -30: +10, capped at 95 with the peak at 4100 or more */
	CHECK_INT(c.duty, 95);
	tick(&c, 4205, ROOM_DK); /* e = 5: -1 */
	CHECK_INT(c.duty, 94);
	tick(&c, 4240, ROOM_DK); /* e = 40 */
	CHECK_INT(c.duty, 54);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	/* Full at a duty of 20 or less. */
	CHECK(tick(&c, 4240, ROOM_DK));
	CHECK_INT(c.duty, 14);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK_INT(c.path, POWERD_PATH_NONE);
	CHECK_INT(charge_output(&c, now), 0);
	/* Restart below 4000: WAIT, then a new start. */
	CHECK(!tick(&c, 4000, ROOM_DK));
	CHECK(tick(&c, 3999, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	CHECK(tick(&c, 3999, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK(charge_present(&c, POWER_CHARGER_NONE, true));
	CHECK_INT(c.state, POWERD_CHARGE_NONE);
	CHECK(!tick(&c, 3700, ROOM_DK));
}

/* The hardware report of 2026-12-14: charge-only mode, a battery at 4070 mV, FULL at the third
   check. Its two or three readings a check all fell in pulses, where the charge current lifts the
   battery by about 130 mV: the minimum was a pulse's voltage, e near 0, and the start duty of 20 is
   already the full threshold. Between pulses the same battery charges on. */
static void check_readings(struct charge *c, const int *mv, int n, bool pulse) {
	now += CHARGE_TICK_MS;
	for (int i = 0; i < n; i++) {
		c->request = pulse ? c->current : 0;
		charge_reading(c, mv[i], pulse ? 0 : 150);
	}
	struct charge_in i = in(ROOM_DK, false);
	charge_tick(c, &i, now);
}

static void test_pulse_readings(void) {
	static const int in_pulse[] = {4215, 4220}, between[] = {4070, 4072};
	struct charge c;
	plugged(&c);
	check_readings(&c, between, 2, false); /* the start: duty 20, no current yet */
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.duty, CHARGE_DUTY_START);
	check_readings(&c, between, 2, false); /* e = -130: 40 */
	CHECK_INT(c.duty, 40);
	check_readings(&c, in_pulse, 2, true); /* e = 15: 25 */
	CHECK_INT(c.step.samples, 2);
	CHECK_INT(c.step.in_pulse, 2);
	CHECK_INT(c.step.q, CHARGE_Q_MAX);
	CHECK_INT(c.step.target, 4200);
	CHECK_INT(c.step.e, 15);
	CHECK_INT(c.step.duty_before, 40);
	CHECK_INT(c.step.duty_after, 25);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	check_readings(&c, in_pulse, 2, true); /* 10: the false FULL, three checks after the start */
	CHECK_INT(c.step.duty_after, 10);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	plugged(&c);
	check_readings(&c, between, 2, false);
	for (int k = 0; k < 3; k++)
		check_readings(&c, between, 2, false);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.step.in_pulse, 0);
	CHECK_INT(c.step.e, -130);
	CHECK_INT(c.step.duty_before, 60);
	CHECK_INT(c.duty, 80);
}

/* The second hardware report of 2026-12-14 (phone on, 94 s): readings between pulses, but soon
   after one, still read 4216-4250 mV, while the battery rests at 4010-4040 mV. The photos' checks:
   with only those two or three readings L was often a lifted one, e went positive and the duty
   fell to 19: FULL after 50 s. With one more reading at the end of every off period (D99) L is
   the rested voltage, and the duty climbs to the cap. */
static void post_pulse_check(struct charge *c, bool pre_pulse_readings) {
	now += CHARGE_TICK_MS;
	c->request = 0;
	if (!pre_pulse_readings) {
		charge_reading(c, 4221, 150); /* the 2 s readings, 150 ms after a pulse */
		charge_reading(c, 4218, 120);
	} else if (c->current == 0) {
		charge_reading(c, 4030, CHARGE_REST_NONE);
	} else {
		charge_peak(c, 4221); /* the 2 s readings give only H while pulsing (D99) */
		charge_peak(c, 4218);
		uint32_t off = charge_off_ms(c->duty), period = CHARGE_PULSE_ON_MS + off;
		for (uint32_t t = 0; t + period <= CHARGE_TICK_MS; t += period)
			charge_reading(c, 4020 + (int)(t / period % 3) * 5, off);
	}
	struct charge_in i = in(ROOM_DK, false);
	charge_tick(c, &i, now);
}

static void test_post_pulse(void) {
	struct charge c;
	/* The photos' L values, check by check: FULL at duty 64 - 45 = 19. */
	static const int photo_low[] = {4216, 4012, 4218, 4038, 4027, 4245};
	plugged(&c);
	tick(&c, 4030, ROOM_DK);
	c.duty = 39;
	for (unsigned k = 0; k < sizeof(photo_low) / sizeof(photo_low[0]); k++) {
		if (k == 5)
			c.duty = 64; /* t9 is not in the photos */
		tick(&c, photo_low[k], ROOM_DK);
	}
	CHECK_INT(c.step.e, 45);
	CHECK_INT(c.step.duty_after, 19);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* Only the 2 s readings: FULL. */
	plugged(&c);
	tick(&c, 4030, ROOM_DK);
	for (int k = 0; k < 4 && c.state == POWERD_CHARGE_ACTIVE; k++)
		post_pulse_check(&c, false);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* With the readings at the end of each off period: no FULL, the duty climbs to 95. */
	plugged(&c);
	tick(&c, 4030, ROOM_DK);
	for (int k = 0; k < 12; k++) {
		post_pulse_check(&c, true);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		/* L came from a reading at the end of an off period */
		if (k > 0)
			CHECK_INT(c.step.low_rest, charge_off_ms(c.step.duty_before));
	}
	CHECK_INT(c.step.rest_min, 4); /* duty 95: one tick off */
	CHECK_INT(c.duty, CHARGE_DUTY_CAP);
	CHECK(c.step.e <= -170);
}

static void test_pulsed_target(void) {
	struct charge c;
	/* A weak battery: duty 100 and the ceiling at once. */
	plugged(&c);
	tick(&c, 3500, ROOM_DK);
	CHECK_INT(c.duty, CHARGE_DUTY_LOW);
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	/* The sampling's health lowers the target by 10 mV a point: q 90 -> target 4100. */
	struct charge_in i = in(ROOM_DK, false);
	i.q = 90;
	c.duty = 50;
	tick_in(&c, 4100, i); /* e = 0: unchanged */
	CHECK_INT(c.duty, 50);
	/* The battery's own correction: board 2980 + 200 = battery 3150, 5 * 20 / 10 = 10 mV. The
	   board is then 3180, outside 2930-3130, so the path is stepped: check through a low board. */
	plugged(&c);
	tick(&c, 3700, 2850); /* battery 2820: 5 * 10 / 10 = 5 mV lower; board 2850: stepped */
	CHECK_INT(c.path, POWERD_PATH_STEPPED);
}

static void test_stepped(void) {
	struct charge c;
	plugged(&c);
	CHECK(tick(&c, 3700, HOT_DK)); /* 3710 corrected: no current at the start */
	CHECK_INT(c.path, POWERD_PATH_STEPPED);
	CHECK_INT(c.ceiling, CHARGE_WALL_MA);
	CHECK_INT(c.current, 0);
	CHECK_INT(c.last_low, 3710);
	CHECK(tick(&c, 3700, HOT_DK));
	CHECK_INT(c.current, 450);
	CHECK_INT(power_charge_code(charge_output(&c, now)), 4);
	CHECK(!tick(&c, 3800, HOT_DK)); /* at the ceiling */
	CHECK(!tick(&c, 4100, HOT_DK)); /* 4110: kept */
	CHECK(tick(&c, 4195, HOT_DK));  /* 4205: 450 <= 2 * 450, so 0: full */
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* A weak start takes the ceiling at once, in the cold too. */
	plugged(&c);
	tick(&c, 3500, COLD_DK);
	CHECK_INT(c.path, POWERD_PATH_STEPPED);
	CHECK_INT(c.current, 450);
	CHECK_INT(c.last_low, 3520);
}

static void test_onoff(void) {
	struct charge c;
	plugged(&c);
	CHECK(tick_in(&c, 3500, in(ROOM_DK, true)));
	CHECK_INT(c.path, POWERD_PATH_ONOFF);
	CHECK_INT(charge_output(&c, now), CHARGE_NO_LIMIT);
	CHECK_INT(charge_next_ms(&c, now), UINT32_MAX);
	CHECK(!tick_in(&c, 4150, in(ROOM_DK, true)));
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	/* The call ends: pulsed, with the duty of the start. */
	CHECK(tick(&c, 4150, ROOM_DK));
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	plugged(&c);
	tick_in(&c, 3700, in(ROOM_DK, true));
	CHECK_INT(c.current, 0);
	tick_in(&c, 4099, in(ROOM_DK, true));
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	CHECK(tick_in(&c, 4201, in(ROOM_DK, true)));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

static void test_already_full(void) {
	struct charge c;
	plugged(&c);
	charge_reading(&c, 4100, CHARGE_REST_NONE);
	charge_reading(&c, 4151, CHARGE_REST_NONE); /* the highest reading of the interval counts */
	struct charge_in i = in(ROOM_DK, false);
	CHECK(charge_tick(&c, &i, now));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

static void test_temperature(void) {
	struct charge c;
	int tb0 = CHARGE_TB_MIN_DK + CHARGE_TB_OFFSET_DK; /* the board at a battery of 0 C */
	int tb45 = CHARGE_TB_MAX_DK + CHARGE_TB_OFFSET_DK;

	plugged(&c);
	CHECK(tick(&c, 3700, tb0));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_TEMPERATURE);
	/* 5 K of hysteresis after a failed check. */
	CHECK(!tick(&c, 3700, tb0 + CHARGE_TB_HYST_DK));
	CHECK(tick(&c, 3700, tb0 + CHARGE_TB_HYST_DK + 1));
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	/* Too warm to start: waits, without a pause. */
	plugged(&c);
	CHECK(!tick(&c, 3700, tb45 - CHARGE_START_DK));
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	CHECK(tick(&c, 3700, tb45 - CHARGE_START_DK - 1));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	/* A pause while charging stops the current and goes back with none until the next check. */
	tick(&c, 3700, tb45 - CHARGE_START_DK - 1);
	CHECK(c.current != 0);
	CHECK(tick(&c, 3700, tb45));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(charge_output(&c, now), 0);
	CHECK(!tick(&c, 3700, tb45 - 1));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED); /* the hysteresis */
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.current, 0);
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK(c.current != 0);
	/* System OK: the board at most 60 C ... */
	plugged(&c);
	tick(&c, 3700, ROOM_DK);
	struct charge_in i = in(ROOM_DK, false);
	i.q = CHARGE_Q_MIN - 1; /* ... and the sampling's health at least 80. */
	CHECK(tick_in(&c, 3700, i));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(charge_q(100, true), 100);
	CHECK_INT(charge_q(100, false), 99);
	CHECK_INT(charge_q(0, false), 0);
}

static void test_stale(void) {
	struct charge c;
	plugged(&c);
	tick(&c, 3700, ROOM_DK);
	tick(&c, 3700, ROOM_DK);
	struct charge_in i = in(ROOM_DK, false);
	i.temp_ok = false;
	CHECK(tick_in(&c, 3700, i));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_NO_TEMPERATURE);
	CHECK_INT(charge_output(&c, now), 0);
	now += CHARGE_TICK_MS;
	i.temp_ok = true;
	CHECK(charge_tick(&c, &i, now)); /* no reading in the interval */
	CHECK_INT(c.reason, POWERD_CHARGE_NO_VOLTAGE);
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
}

static void test_guard(void) {
	struct charge c;
	plugged(&c);
	tick(&c, 4160, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* In FULL too (the stock: states 0 and 1 with the accessory supply on; FW89 always). */
	for (unsigned i = 0; i < CHARGE_GUARD_COUNT; i++)
		CHECK(!tick(&c, 4251, ROOM_DK));
	CHECK(tick(&c, 4251, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_FAULT);
	CHECK_INT(c.reason, POWERD_CHARGE_OVERVOLTAGE);
	CHECK(!tick(&c, 3700, ROOM_DK)); /* latched */
	CHECK(charge_present(&c, POWER_CHARGER_NONE, true));
	plugged(&c);
	for (unsigned i = 0; i < CHARGE_GUARD_COUNT; i++)
		tick(&c, 4251, ROOM_DK);
	tick(&c, 4250, ROOM_DK); /* not above: counts again from 0 */
	for (unsigned i = 0; i < CHARGE_GUARD_COUNT; i++)
		tick(&c, 4251, ROOM_DK);
	CHECK(c.state != POWERD_CHARGE_FAULT);
}

static void test_timeout(void) {
	struct charge c;
	plugged(&c);
	tick(&c, 3500, HOT_DK); /* stepped: the current kept while low */
	for (unsigned i = 1; i < CHARGE_DEADLINE_TICKS; i++)
		tick(&c, 3500, HOT_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK(tick(&c, 3500, HOT_DK));
	CHECK_INT(c.state, POWERD_CHARGE_FAULT);
	CHECK_INT(c.reason, POWERD_CHARGE_TIMEOUT);
	/* A call stretches the deadline (fact 31). */
	plugged(&c);
	tick(&c, 3500, ROOM_DK);
	for (unsigned i = 0; i < 10; i++)
		tick_in(&c, 3500, in(ROOM_DK, true));
	CHECK_INT(c.ticks, 10);
	CHECK_INT(c.deadline, CHARGE_DEADLINE_TICKS + 10);
	/* Full at the deadline when the peak is above 4150. */
	c.deadline = c.ticks + 1;
	CHECK(tick(&c, 4151, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

static void test_events(void) {
	struct charge c;
	charge_init(&c);
	CHECK(!charge_events(&c, POWER_CHARGER_EVT_OVERVOLTAGE)); /* no supply */
	plugged(&c);
	tick(&c, 3500, ROOM_DK);
	CHECK(!charge_events(&c, POWER_CHARGER_EVT_UNKNOWN4 | POWER_CHARGER_EVT_CHARGER));
	CHECK(charge_events(&c, POWER_CHARGER_EVT_UNEXPECTED));
	CHECK_INT(c.reason, POWERD_CHARGE_UNEXPECTED);
	CHECK_INT(charge_output(&c, now), 0);
	CHECK(!charge_events(&c, POWER_CHARGER_EVT_SHORT)); /* the first fault stays */
	plugged(&c);
	CHECK(charge_events(&c, POWER_CHARGER_EVT_SHORT));
	CHECK_INT(c.reason, POWERD_CHARGE_SHORT);
	plugged(&c);
	CHECK(charge_events(&c, POWER_CHARGER_EVT_OVERVOLTAGE));
	CHECK_INT(c.reason, POWERD_CHARGE_PMIC_OVERVOLTAGE);
	plugged(&c);
	CHECK(charge_fault(&c, POWERD_CHARGE_REFUSED));
	CHECK(!charge_fault(&c, POWERD_CHARGE_TIMEOUT));
	CHECK_INT(c.reason, POWERD_CHARGE_REFUSED);
}

static void test_unsupported(void) {
	struct charge c;
	charge_init(&c);
	CHECK(charge_present(&c, POWER_CHARGER_USB, true));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_UNSUPPORTED);
	CHECK(!tick(&c, 3500, ROOM_DK));
	CHECK_INT(charge_output(&c, now), 0);
	CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true)); /* USB to a charger */
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	charge_init(&c);
	CHECK(charge_present(&c, POWER_CHARGER_CHARGER, false)); /* a phone that may not charge */
	CHECK_INT(c.reason, POWERD_CHARGE_UNSUPPORTED);
	CHECK(!tick(&c, 3500, ROOM_DK));
}

static void test_codes(void) {
	static const unsigned int ma[] = {
	        0, 74, 75, 149, 150, 299, 300, 399, 400, 450, 499, 500, CHARGE_NO_LIMIT};
	static const unsigned int code[] = {0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 5, 5};
	for (unsigned int i = 0; i < sizeof(ma) / sizeof(ma[0]); i++)
		CHECK_INT(power_charge_code(ma[i]), code[i]);
	uint8_t clr = 0, set = 0;
	CHECK(power_charge_bits(4, POWER_CHARGER_CHARGER, &clr, &set));
	CHECK_INT(clr, 0x13);
	CHECK_INT(set, 0x83);
	CHECK(power_charge_bits(1, POWER_CHARGER_CHARGER, &clr, &set));
	CHECK_INT(set, 0x80);
	CHECK(power_charge_bits(5, POWER_CHARGER_CHARGER, &clr, &set));
	CHECK_INT(clr, 0x90);
	CHECK_INT(set, 0x00);
	CHECK(power_charge_bits(2, POWER_CHARGER_USB, &clr, &set));
	CHECK_INT(clr, 0x03);
	CHECK_INT(set, 0x91);
	CHECK(!power_charge_bits(5, POWER_CHARGER_USB, &clr, &set));
	CHECK(!power_charge_bits(0, POWER_CHARGER_CHARGER, &clr, &set));
	CHECK(!power_charge_bits(4, POWER_CHARGER_NONE, &clr, &set));
}

/* The third hardware report of 2026-12-14 (wall charger, battery 25 C): from L near 3750 mV the
   duty climbs by 20 a check to 100, as the stock's (e < -60). At 100 there is no off period, so
   no reading came at the end of one, and each check paused for "no voltage" before the
   2 s readings of the pause resumed it. Like the stock (fact 55), the current now stays on and
   the 2 s readings give L. One interval as powerd feeds it: the readings at the ends of the off
   periods (rested), and three 2 s readings (in a pulse at 80, the 4230 mV peak). */
static void trace_interval(struct charge *c, int rested, int loaded) {
	now += CHARGE_TICK_MS;
	if (c->state == POWERD_CHARGE_ACTIVE && c->current != 0 && !charge_continuous(c)) {
		uint32_t off = charge_off_ms(c->duty);
		for (uint32_t t = 0; t + CHARGE_PULSE_ON_MS + off <= CHARGE_TICK_MS;
		        t += CHARGE_PULSE_ON_MS + off) {
			c->request = 0;
			charge_reading(c, rested, off);
		}
		charge_peak(c, loaded);
	} else {
		c->request = c->current;
		for (int k = 0; k < 3; k++)
			charge_reading(c, c->current != 0 ? loaded : rested, CHARGE_REST_NONE);
	}
	struct charge_in i = in(ROOM_DK, false);
	charge_tick(c, &i, now);
}

static void test_duty_100(void) {
	static const int rested[] = {3742, 3754, 3757, 3786, 3832};
	static const int loaded[] = {3760, 3760, 3803, 4230, 3931};
	static const int duty[] = {20, 40, 60, 80, 100};
	struct charge c;
	plugged(&c);
	for (int k = 0; k < 5; k++) {
		trace_interval(&c, rested[k], loaded[k]);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		CHECK_INT(c.duty, duty[k]);
		if (k > 0)
			CHECK_INT(c.step.e, rested[k] - 4200); /* never the 4230 mV in-pulse peak */
	}
	CHECK(charge_continuous(&c));
	CHECK_INT(charge_output(&c, now + 98), CHARGE_NO_LIMIT);
	/* A minute at 100 with the battery under current at 3876-3925 mV: no pause, no restart. */
	uint32_t ticks = c.ticks;
	for (int k = 0; k < 12; k++) {
		trace_interval(&c, 0, 3876 + 4 * k);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		CHECK_INT(c.reason, POWERD_CHARGE_OK);
		CHECK_INT(c.duty, 100);
		CHECK_INT(c.step.samples, 3);
		CHECK_INT(c.step.in_pulse, 3);
	}
	CHECK_INT(c.ticks, ticks + 12);
	/* A peak of 4100 mV or more caps the duty at 95: pulses again, one tick off. */
	trace_interval(&c, 0, 4105); /* e = -95: +20, capped */
	CHECK_INT(c.duty, CHARGE_DUTY_CAP);
	CHECK(!charge_continuous(&c));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(charge_off_ms(95), 4);
	CHECK_INT(charge_off_ms(96), 0);
	CHECK_INT(charge_off_ms(20), 396);

	/* The old feed (only rested readings for L, none at 100): the pause of the report. */
	plugged(&c);
	for (int k = 0; k < 5; k++)
		trace_interval(&c, rested[k], loaded[k]);
	now += CHARGE_TICK_MS;
	charge_peak(&c, 3925);
	struct charge_in i = in(ROOM_DK, false);
	charge_tick(&c, &i, now);
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_NO_VOLTAGE);
}

/* The owner's charge log of 2026-12-14 (late), 02:22:21-02:23:11: duty 95 with in-pulse peaks
   of 4506-4593 mV and rested lows of 4134-4239 mV. The stock's regulator (facts 37, 52, 55,
   56) gives the same duty at every check and FULL at L 4213 (e 13: 22 -> 9), and H above the
   4250 mV guard changes nothing but the cap at 95. */
static void test_duty_95_trace(void) {
	static const struct {
		int high, low, duty;
	} log[] = {{4506, 4189, 95}, {4520, 4204, 94}, {4590, 4239, 55}, {4515, 4134, 75},
	        {4515, 4178, 82}, {4547, 4204, 81}, {4561, 4169, 91}, {4593, 4239, 52},
	        {4558, 4181, 58}, {4558, 4236, 22}, {4523, 4213, 9}};
	struct charge c;
	plugged(&c);
	tick(&c, 4070, ROOM_DK);
	c.duty = 95;
	c.current = CHARGE_NO_LIMIT;
	for (unsigned k = 0; k < sizeof(log) / sizeof(log[0]); k++) {
		now += CHARGE_TICK_MS;
		c.request = 0;
		charge_reading(&c, log[k].low, charge_off_ms(c.duty));
		charge_peak(&c, log[k].high);
		struct charge_in i = in(ROOM_DK, false);
		charge_tick(&c, &i, now);
		CHECK_INT(c.step.duty_after, log[k].duty);
		CHECK_INT(c.state, k + 1 < sizeof(log) / sizeof(log[0]) ? POWERD_CHARGE_ACTIVE
		                                                         : POWERD_CHARGE_FULL);
	}
	CHECK_INT(c.last_low, 4213);
	CHECK_INT(c.guard, 0); /* the guard looks at L (fact 36), never above 4250 here */
}

int main(void) {
	test_pulsed();
	test_pulse_readings();
	test_post_pulse();
	test_duty_100();
	test_duty_95_trace();
	test_pulsed_target();
	test_stepped();
	test_onoff();
	test_already_full();
	test_temperature();
	test_stale();
	test_guard();
	test_timeout();
	test_events();
	test_unsupported();
	test_codes();
	return check_result("test_charge");
}
