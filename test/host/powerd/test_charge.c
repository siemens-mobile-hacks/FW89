/* SPDX-License-Identifier: MIT */
/*
 * powerd's charging state machine (services/powerd/src/charge.c; doc/hw/charging.md facts
 * 28-48, D98) on simulated AMC cycles (src/amc.c, facts 54, 69-75, D107): the three regulator
 * paths and their full conditions, the pulse timing in ticks, the start, the restart, the
 * temperature window and its hysteresis, system OK, FW89's stricter handling of stale readings and
 * the guard in every state, the timeout and its stretch, USB and phones that may not charge; the
 * cycle's slots, hold and periods; and platform's current codes and CHARGE_CONTROL bits (facts 15,
 * 16, 48).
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

static struct amc_cycle cycle(int low, int high) {
	return (struct amc_cycle){.low = low, .high = high, .n = 1, .rest_min = CHARGE_REST_NONE,
	        .low_rest = CHARGE_REST_NONE};
}

static bool tick_in(struct charge *c, int mv, struct charge_in i) {
	now += CHARGE_TICK_MS;
	i.cycle = cycle(mv, mv);
	return charge_tick(c, &i, now);
}

static bool tick_lh(struct charge *c, int low, int high) {
	struct charge_in i = in(ROOM_DK, false);
	now += CHARGE_TICK_MS;
	i.cycle = cycle(low, high);
	return charge_tick(c, &i, now);
}

static bool tick(struct charge *c, int mv, int dk) {
	return tick_in(c, mv, in(dk, false));
}

static void plugged(struct charge *c) {
	charge_init(c);
	CHECK(charge_present(c, POWER_CHARGER_CHARGER, true));
	CHECK_INT(c->state, POWERD_CHARGE_WAIT);
	CHECK_INT(charge_output(c), 0);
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
	CHECK_INT(charge_output(&c), 0);
	unsigned on, off;
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 0);
	/* e = 3700 - 4200 = -500: not below -500, so +20. */
	CHECK(tick(&c, 3700, ROOM_DK));
	CHECK_INT(c.duty, 40);
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	CHECK_INT(power_charge_code(c.current), 5);
	/* 21 ticks on, then off for (10000 / 40 - 100) ms in whole ticks: 32 ticks = 147 ms. */
	CHECK_INT(charge_output(&c), CHARGE_NO_LIMIT);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 21);
	CHECK_INT(off, 32);
	CHECK_INT(charge_off_ms(40), 147);
	CHECK(!tick(&c, 3699, ROOM_DK)); /* e = -501: duty 100, the current unchanged */
	CHECK_INT(c.duty, 100);
	/* Duty 100: no off period (fact 55), the current stays on. */
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 21);
	CHECK_INT(off, 0);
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
	CHECK_INT(charge_output(&c), 0);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 0);
	CHECK_INT(charge_amc_period(&c), AMC_SLOW_MS);
	CHECK_INT(charge_status(&c), 3);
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

/* The off periods in whole ticks (fact 55). */
static void test_off_ticks(void) {
	for (int d = 91; d <= 95; d++)
		CHECK_INT(charge_off_ticks(d), 1);
	CHECK_INT(charge_off_ticks(90), 2);
	CHECK_INT(charge_off_ticks(40), 32);
	CHECK_INT(charge_off_ticks(20), 86);
	for (int d = 96; d <= 100; d++)
		CHECK_INT(charge_off_ticks(d), 0);
	CHECK_INT(charge_off_ticks(0), 0);
	CHECK_INT(charge_off_ms(95), 4);
	CHECK_INT(charge_off_ms(20), 396);
}

/* The cycle (facts 54, 69-75): the ring's battery slots, a cycle's lowest and highest sample, the
   hold over an empty cycle, a slow cycle's last lap. */
static void test_amc(void) {
	unsigned n = 0;
	for (unsigned k = 0; k < AMC_LAP; k++)
		n += amc_battery_slot(k);
	CHECK_INT(n, 44);
	uint32_t mask[(AMC_LAP + 31) / 32];
	amc_mask(mask);
	CHECK_INT(mask[0], 0xFFFE0071u); /* slots 0, 4-6, 17-31 */
	CHECK_INT(mask[1], 0x01FFFFFFu); /* 32-56 */
	CHECK_INT(mask[2], 0);

	struct amc a;
	amc_init(&a, AMC_FAST_MS, 1000);
	CHECK(amc_sampling(&a, 1000));
	amc_sample(&a, 4300, true, CHARGE_REST_NONE);
	amc_sample(&a, 4150, false, 4);
	amc_sample(&a, 4310, true, CHARGE_REST_NONE);
	amc_sample(&a, -1, false, 4); /* a failed conversion */
	CHECK_INT(amc_end(&a, 1000 + AMC_FAST_MS - 1), -1);
	CHECK_INT(amc_end(&a, 1000 + AMC_FAST_MS), 1);
	CHECK_INT(a.last.low, 4150);
	CHECK_INT(a.last.high, 4310);
	CHECK_INT(a.last.n, 3);
	CHECK_INT(a.last.in_pulse, 2);
	CHECK_INT(a.last.low_rest, 4);
	/* No battery sample: the last values hold, and Q falls. */
	CHECK_INT(amc_end(&a, 1000 + 2 * AMC_FAST_MS), 0);
	CHECK_INT(a.last.low, 4150);
	CHECK_INT(a.cycles, 2);
	/* Slow: only the last lap converts. */
	amc_rate(&a, AMC_SLOW_MS);
	uint32_t t0 = a.start_ms;
	CHECK(!amc_sampling(&a, t0 + 1000));
	CHECK(!amc_sampling(&a, t0 + AMC_SLOW_MS - AMC_LAP_MS - 1));
	CHECK(amc_sampling(&a, t0 + AMC_SLOW_MS - AMC_LAP_MS));
	CHECK_INT(AMC_LAP_MS, 410);
	CHECK_INT(charge_q(100, true), 100);
	CHECK_INT(charge_q(100, false), 99);
	CHECK_INT(charge_q(0, false), 0);
}

/* Ticks of the pulsed path as the tick's interrupt sees them: on 21 ticks, off charge_off_ticks;
   a slot converts at the end of its tick. The battery reads on in a pulse, rest after an off tick
   of 4.6 ms. Returns the cycle of 700 ms that starts at tick t0. */
static struct amc_cycle pulse_cycle(int duty, int on, int rest, uint32_t t0) {
	struct amc a;
	amc_init(&a, AMC_FAST_MS, 0);
	unsigned off = charge_off_ticks(duty), period = CHARGE_PULSE_ON_TICKS + off;
	for (uint32_t t = t0; t < t0 + 152; t++) {
		if (!amc_battery_slot(t % AMC_LAP))
			continue;
		bool pulse = t % period < CHARGE_PULSE_ON_TICKS;
		uint32_t since = (t % period) - CHARGE_PULSE_ON_TICKS + 1;
		amc_sample(&a, pulse ? on : rest, pulse,
		        pulse ? CHARGE_REST_NONE : since * CHARGE_OS_TICK_US / 1000u);
	}
	amc_end(&a, AMC_FAST_MS);
	return a.last;
}

/* The EL71 event (charging-overvoltage.md): duty at the cap of 95, one tick off in 22. As the
   stock's mode 2 (fact 75) the cycle's lowest sample is the one at the end of an off tick, when a
   battery slot falls there: 4.6 ms of rest, not D99's 10 ms. At duty 100 every sample is in the
   current (fact 55). */
static void test_cycle_duty(void) {
	struct amc_cycle c = pulse_cycle(95, 4300, 4150, 0);
	CHECK_INT(c.low, 4150);
	CHECK_INT(c.high, 4300);
	CHECK_INT(c.low_rest, 4);
	CHECK(c.in_pulse > 0 && c.in_pulse < c.n);
	c = pulse_cycle(100, 4300, 4150, 0);
	CHECK_INT(c.low, 4300);
	CHECK_INT(c.in_pulse, c.n);
	/* In every phase of the lap a 700 ms cycle at duty 95 has such a sample. */
	for (uint32_t t0 = 0; t0 < AMC_LAP; t0++)
		CHECK_INT(pulse_cycle(95, 4300, 4150, t0).low, 4150);
}

/* The first hardware report of 2026-12-14 (charge-only, a battery at 4070 mV): the false FULL
   came from L taken in pulses. With the cycle's L at the end of the off ticks the duty climbs. */
static void test_pulse_readings(void) {
	struct charge c;
	plugged(&c);
	tick_lh(&c, 4070, 4072); /* the start: duty 20 */
	CHECK_INT(c.duty, CHARGE_DUTY_START);
	tick_lh(&c, 4070, 4220); /* e = -130: 40 */
	CHECK_INT(c.duty, 40);
	tick_lh(&c, 4072, 4220);
	CHECK_INT(c.duty, 60);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.step.target, 4200);
	CHECK_INT(c.step.e, -128);
	CHECK_INT(c.last_high, 4220);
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
	CHECK_INT(power_charge_code(charge_output(&c)), 4);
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
	CHECK_INT(charge_output(&c), CHARGE_NO_LIMIT);
	unsigned on, off;
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 0); /* no pulses on the on/off path */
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
	CHECK(tick_lh(&c, 4100, 4151)); /* the cycle's highest sample counts */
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
	CHECK_INT(charge_output(&c), 0);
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
	CHECK_INT(charge_status(&c), 5);
	CHECK_INT(charge_amc_period(&c), AMC_SLOW_MS);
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
	CHECK_INT(charge_output(&c), 0);
	now += CHARGE_TICK_MS;
	i.temp_ok = true;
	i.cycle = cycle(-1, -1);
	CHECK(charge_tick(&c, &i, now)); /* no battery sample since the supply came */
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

/* FW89's own faults latch until the supply goes; the PMIC's events have none (D107). */
static void test_faults(void) {
	struct charge c;
	plugged(&c);
	CHECK(charge_fault(&c, POWERD_CHARGE_REFUSED));
	CHECK(!charge_fault(&c, POWERD_CHARGE_TIMEOUT));
	CHECK_INT(c.reason, POWERD_CHARGE_REFUSED);
	CHECK_INT(charge_status(&c), 4);
	CHECK(!tick(&c, 3700, ROOM_DK));
	CHECK_INT(charge_output(&c), 0);
}

static void test_unsupported(void) {
	struct charge c;
	charge_init(&c);
	CHECK(charge_present(&c, POWER_CHARGER_USB, true));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_UNSUPPORTED);
	CHECK(!tick(&c, 3500, ROOM_DK));
	CHECK_INT(charge_output(&c), 0);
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
		tick_lh(&c, log[k].low, log[k].high);
		CHECK_INT(c.step.duty_after, log[k].duty);
		CHECK_INT(c.state, k + 1 < sizeof(log) / sizeof(log[0]) ? POWERD_CHARGE_ACTIVE
		                                                         : POWERD_CHARGE_FULL);
	}
	CHECK_INT(c.last_low, 4213);
	CHECK_INT(c.guard, 0); /* the guard looks at L (fact 36), never above 4250 here */
}

int main(void) {
	test_pulsed();
	test_off_ticks();
	test_amc();
	test_cycle_duty();
	test_pulse_readings();
	test_duty_95_trace();
	test_pulsed_target();
	test_stepped();
	test_onoff();
	test_already_full();
	test_temperature();
	test_stale();
	test_guard();
	test_timeout();
	test_faults();
	test_unsupported();
	test_codes();
	return check_result("test_charge");
}
