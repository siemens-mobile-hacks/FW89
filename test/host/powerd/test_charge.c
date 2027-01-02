/* SPDX-License-Identifier: MIT */
/*
 * powerd's charging state machine (services/powerd/src/charge.c; doc/hw/charging.md facts
 * 28-48, D98) on simulated AMC cycles (src/amc.c, facts 54, 69-75, D107): the three regulator
 * paths and their full conditions, the pulse timing in ticks, the start, the restart, the
 * temperature window and its hysteresis, system OK, readings that stop, no temperature and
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
	static uint32_t cycles; /* the sampler runs: a new AMC cycle for every check */
	return (struct charge_in){.temp_ok = true, .dk = dk, .busy = busy, .q = CHARGE_Q_MAX, .cycles = ++cycles};
}

static struct amc_cycle cycle(int low, int high) {
	return (struct amc_cycle){.low = low,
	        .high = high,
	        .pulse_low = -1,
	        .n = 1,
	        .rest_min = CHARGE_REST_NONE,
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

/* Without the steady path (D208): the stock's regulator to its end, with the in-pulse limit. FW89
   comes back to it when the PMIC doesn't limit the current. */
static void plugged_stock(struct charge *c) {
	plugged(c);
	c->probe.unlimited = true;
}

static void test_pulsed(void) {
	struct charge c;
	plugged_stock(&c);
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
	c.probe.unlimited = false;
	c.ticks = CHARGE_FUTILE_TICKS;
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
	amc_sample(&a, 4300, true, false, CHARGE_REST_NONE);
	amc_sample(&a, 4150, false, false, 4);
	amc_sample(&a, 4310, true, false, CHARGE_REST_NONE);
	amc_sample(&a, -1, false, false, 4); /* a failed conversion */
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
	/* Slow: only the last lap converts. */
	amc_rate(&a, AMC_SLOW_MS);
	uint32_t t0 = a.start_ms;
	CHECK(!amc_sampling(&a, t0 + 1000));
	CHECK(!amc_sampling(&a, t0 + AMC_SLOW_MS - AMC_LAP_MS - 1));
	CHECK(amc_sampling(&a, t0 + AMC_SLOW_MS - AMC_LAP_MS));
	CHECK_INT(AMC_LAP_MS, 410);
	/* A new rate starts a new cycle: in-pulse samples from before it don't reach its H (the E71's
	   full at 21:27:47 kept high=4342 with no current for the first slow cycle). */
	amc_rate(&a, AMC_FAST_MS);
	amc_sample(&a, 4342, true, false, CHARGE_REST_NONE);
	amc_rate(&a, AMC_SLOW_MS);
	amc_sample(&a, 4144, false, false, 30);
	CHECK_INT(amc_end(&a, a.start_ms + AMC_SLOW_MS), 1);
	CHECK_INT(a.last.high, 4144);
	CHECK_INT(a.last.low, 4144);
}

/* Q against the SGOLD2 stocks' own code run without buffers (charging.md fact 83). */
static void test_health(void) {
	struct amc_health h;
	amc_health_init(&h, AMC_FAST_MS, 1000);
	uint32_t t = 1000;
	/* A sampler that is a little late misses nothing. */
	for (int k = 0; k < 50; k++) {
		CHECK_INT(amc_health(&h, AMC_FAST_MS, t + 750), CHARGE_Q_MAX);
		amc_health_cycle(&h, t += 750);
	}
	CHECK_INT(h.cycles, 50);
	/* Whoever asks, and however seldom: Q goes by the time. */
	struct amc_health seldom = h;
	uint32_t below = 0;
	for (uint32_t ms = 0; ms < 130000 && !below; ms += 20)
		if (amc_health(&h, AMC_FAST_MS, t + ms) < CHARGE_Q_MIN)
			below = ms;
	CHECK(below >= 168 * AMC_FAST_MS && below <= 169 * AMC_FAST_MS);
	CHECK_INT(amc_health(&seldom, AMC_FAST_MS, t + below), CHARGE_Q_MIN - 1);
	/* Paused, the cycles are slow, and each lifts it by 1. */
	t += below;
	amc_health(&h, AMC_SLOW_MS, t);
	CHECK_INT(amc_health(&h, AMC_SLOW_MS, t + AMC_SLOW_MS), CHARGE_Q_MIN - 1);
	amc_health_cycle(&h, t + AMC_SLOW_MS);
	CHECK_INT(h.q, CHARGE_Q_MIN);
	/* Slow: one step for each missed cycle. */
	amc_health_init(&h, AMC_SLOW_MS, 0);
	CHECK_INT(amc_health(&h, AMC_SLOW_MS, 20 * AMC_SLOW_MS), 81);
	CHECK_INT(amc_health(&h, AMC_SLOW_MS, 22 * AMC_SLOW_MS), 79);
	/* The change to fast cycles doesn't count the slow one's time as missed. */
	amc_health_init(&h, AMC_SLOW_MS, 0);
	CHECK_INT(amc_health(&h, AMC_FAST_MS, 29000), CHARGE_Q_MAX);
	CHECK_INT(amc_health(&h, AMC_FAST_MS, 29000 + 8 * AMC_FAST_MS), CHARGE_Q_MAX);
	CHECK_INT(amc_health(&h, AMC_FAST_MS, 29000 + 9 * AMC_FAST_MS), CHARGE_Q_MAX - 1);
	amc_health_init(&h, AMC_FAST_MS, 0);
	CHECK_INT(amc_health(&h, AMC_FAST_MS, 3600000), 0);
}

/* One AMC cycle with the given samples. */
static void run_cycle(struct amc *a, int low, int high) {
	amc_sample(a, low, false, false, 4);
	amc_sample(a, high, true, false, CHARGE_REST_NONE);
	CHECK_INT(amc_end(a, a->start_ms + a->period_ms), 1);
}

/* H covers every cycle since the last check (facts 32, 56): a peak in the first of a check's seven
   cycles still limits the duty, and the next check no longer sees it. */
static void test_high_since_check(void) {
	struct amc a;
	amc_init(&a, AMC_FAST_MS, 0);
	CHECK_INT(amc_take_high(&a), -1);
	run_cycle(&a, 4150, 4360);
	for (unsigned k = 0; k < 6; k++)
		run_cycle(&a, 4100, 4200);
	CHECK_INT(a.last.high, 4200);
	struct charge c;
	plugged_stock(&c);
	tick_lh(&c, 3900, 3950);
	c.duty = 80;
	struct charge_in i = in(ROOM_DK, false);
	i.cycle = a.last;
	i.cycle.high = amc_take_high(&a);
	CHECK_INT(i.cycle.high, 4360);
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.step.peak, 3);
	CHECK_INT(c.duty, 0);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* No cycle ended since: the last H stays; then only the new cycles count. */
	CHECK_INT(amc_take_high(&a), 4360);
	run_cycle(&a, 4100, 4190);
	run_cycle(&a, 4100, 4180);
	CHECK_INT(amc_take_high(&a), 4190);
	/* 2800 mV or less is no reading. */
	run_cycle(&a, 2700, 2800);
	CHECK_INT(amc_take_high(&a), 4190);
	run_cycle(&a, 2700, 2801);
	CHECK_INT(amc_take_high(&a), 2801);
	/* Samples from before a change of rate don't reach it. */
	amc_sample(&a, 4342, true, false, CHARGE_REST_NONE);
	amc_rate(&a, AMC_SLOW_MS);
	run_cycle(&a, 4140, 4144);
	CHECK_INT(amc_take_high(&a), 4144);
}

/* Samples in transmit bursts (fact 78): not in L nor the in-pulse L, only in H; a cycle of nothing
   else is one without a battery sample. */
static void test_burst_samples(void) {
	struct amc a;
	amc_init(&a, AMC_FAST_MS, 0);
	amc_sample(&a, 4180, true, false, CHARGE_REST_NONE);
	amc_sample(&a, 3900, true, true, CHARGE_REST_NONE);
	amc_sample(&a, 4120, false, false, 4);
	amc_sample(&a, 3800, false, true, 4);
	CHECK_INT(amc_end(&a, AMC_FAST_MS), 1);
	CHECK_INT(a.last.low, 4120);
	CHECK_INT(a.last.pulse_low, 4180);
	CHECK_INT(a.last.n, 2);
	CHECK_INT(a.last.in_pulse, 1);
	CHECK_INT(a.last.bursts, 2);
	/* Only bursts: the last cycle stays, Q counts it as empty, a peak still counts. */
	amc_sample(&a, 4260, true, true, CHARGE_REST_NONE);
	CHECK_INT(amc_end(&a, 2 * AMC_FAST_MS), 0);
	CHECK_INT(a.last.low, 4120);
	CHECK_INT(amc_take_high(&a), 4260);

	/* A call at 4210 mV that bursts pull to 4050: the on/off path stops the current. */
	struct charge c;
	plugged_stock(&c);
	struct charge_in i = in(ROOM_DK, false);
	i.busy = i.radio = true;
	run_cycle(&a, 3900, 3950);
	i.cycle = a.last;
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.path, POWERD_PATH_ONOFF);
	CHECK(c.current > 0);
	amc_sample(&a, 4210, true, false, CHARGE_REST_NONE);
	amc_sample(&a, 4050, true, true, CHARGE_REST_NONE);
	CHECK_INT(amc_end(&a, a.start_ms + a.period_ms), 1);
	i.cycle = a.last;
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.current, 0);
}

/* The E71 tester's log of 2026-12-18 (dmesg.log 21:36:36-21:36:57, GSM on): the duty climbed
   20 -> 40 -> 60 -> 80 -> 94 while H rose 3957 -> 4273, and the PMIC switched the phone off for
   battery overvoltage within seconds; the charging screen had shown L/H 4147/4417 at duty 69.
   FW89 regulated on the rested L, which the stock has only in charge-only mode (D120). */
static const struct {
	int low, high;
} e71_log[] = {{3942, 3957}, {3936, 3948}, {4056, 4180}, {4111, 4231}, {4156, 4273}};

static void test_radio_low(void) {
	struct charge c;
	plugged_stock(&c);
	/* Radio on: L is the cycle's lowest in-pulse sample, taken here as H - 20 mV. The stock's
	   camped regulation: 20, +20 (e -272), +13 (e -40), -11 (e 11), then e 53 ends it. */
	static const int duty[] = {20, 40, 53, 42, 0};
	for (unsigned k = 0; k < 5; k++) {
		struct charge_in i = in(ROOM_DK, false);
		i.radio = true;
		i.cycle = cycle(e71_log[k].low, e71_log[k].high);
		i.cycle.pulse_low = e71_log[k].high - 20;
		i.cycle.in_pulse = 1;
		now += CHARGE_TICK_MS;
		charge_tick(&c, &i, now);
		CHECK_INT(c.step.duty_after, duty[k]);
		CHECK(k == 0 || c.step.pulse_l);
	}
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK_INT(c.last_low, 4253);
	/* No in-pulse sample (charging off, or duty 0): the cycle's L. */
	plugged_stock(&c);
	struct charge_in i = in(ROOM_DK, false);
	i.radio = true;
	i.cycle = cycle(3900, 3900);
	now += CHARGE_TICK_MS;
	charge_tick(&c, &i, now);
	CHECK(!c.step.pulse_l);
	CHECK_INT(c.last_low, 3900);
}

/* The in-pulse limit (D120) on the same log without the radio: no rise above 4250 mV, the S66
   stock's 5 down above 4280, at least 20 (H - 4280) above 4350. */
static void test_peak_limit(void) {
	struct charge c;
	plugged_stock(&c);
	static const struct {
		int low, high, duty, peak;
	} log[] = {{3942, 3957, 20, 0}, {3936, 3948, 40, 0}, {4056, 4180, 60, 0}, {4111, 4231, 80, 0},
	        {4156, 4273, 80, 1}, {4160, 4290, 75, 2}, {4160, 4300, 70, 2}};
	for (unsigned k = 0; k < sizeof(log) / sizeof(log[0]); k++) {
		tick_lh(&c, log[k].low, log[k].high);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		CHECK_INT(c.duty, log[k].duty);
		CHECK_INT(c.step.peak, log[k].peak);
	}
	/* The screen's 4147 / 4417: 137 above 4280, no more pulses. */
	tick_lh(&c, 4147, 4417);
	CHECK_INT(c.step.peak, 3);
	CHECK_INT(c.step.duty_before, 70);
	CHECK_INT(c.duty, 0);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK_INT(charge_output(&c), 0);
	CHECK(!strcmp(charge_peak_name(3), "hard"));
	/* Lowering is never held back: e = 30 lowers by 30 with H in the hold band. */
	plugged_stock(&c);
	tick_lh(&c, 3900, 3950);
	tick_lh(&c, 3900, 4100);
	CHECK_INT(c.duty, CHARGE_DUTY_START + 20);
	tick_lh(&c, 4230, 4260);
	CHECK_INT(c.duty, CHARGE_DUTY_START + 20 - 30);
	CHECK_INT(c.step.peak, 0);
	/* The owner's EL71 at 03:03:14: L 4262 (e = 62) takes the duty 64 to 2, full; H 4332 in the
	   back-off band doesn't bind, so no "peak limit" is recorded. */
	plugged_stock(&c);
	tick_lh(&c, 3900, 3950);
	c.duty = 64;
	tick_lh(&c, 4262, 4332);
	CHECK_INT(c.step.peak, 0);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* The S66 form: its own H rule is the stage of 5. */
	charge_init_form(&c, CHARGE_FORM_S66, 100);
	CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
	tick_lh(&c, 3800, 3900);
	int duty = c.duty;
	tick_lh(&c, 3800, 4290);
	CHECK_INT(c.step.peak, 0); /* the S66's own fall of 5 is the back-off's: not the limit's */
	CHECK_INT(c.duty, duty - 5);
	duty = c.duty;
	tick_lh(&c, 3800, 4260); /* L under 4000 would add 5 */
	CHECK_INT(c.step.peak, 1);
	CHECK_INT(c.duty, duty);
	tick_lh(&c, 3800, 4400);
	CHECK_INT(c.step.peak, 3);
	CHECK_INT(c.duty, duty - 120 < 0 ? 0 : duty - 120);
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
		amc_sample(&a, pulse ? on : rest, pulse, false,
		        pulse ? CHARGE_REST_NONE : since * CHARGE_OS_TICK_US / 1000u);
	}
	amc_end(&a, AMC_FAST_MS);
	return a.last;
}

/* The EL71 event (charging-overvoltage.md): duty at the cap of 95, one tick off in 22. As the
   stock's mode 2 (fact 75) the cycle's lowest sample is the one at the end of an off tick, when a
   battery slot falls there: 4.6 ms of rest, not 10 ms. At duty 100 every sample is in the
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
	plugged_stock(&c);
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
	plugged_stock(&c);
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
	plugged_stock(&c);
	tick(&c, 3500, COLD_DK);
	CHECK_INT(c.path, POWERD_PATH_STEPPED);
	CHECK_INT(c.current, 450);
	CHECK_INT(c.last_low, 3520);
}

/* The ceiling is the start's (fact 37): a charge begun cold or hot keeps 400 mA when the board comes
   into 20-40 C, on every path. FW89 lowers it when the board gets cold or hot, for good. */
static void test_ceiling(void) {
	static const int start_dk[] = {COLD_DK, HOT_DK};
	for (unsigned k = 0; k < 2; k++) {
		struct charge c;
		charge_init(&c);
		CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
		tick(&c, 3500, start_dk[k]);
		CHECK_INT(c.path, POWERD_PATH_STEPPED);
		tick(&c, 3700, ROOM_DK);
		CHECK_INT(c.path, POWERD_PATH_PULSED);
		CHECK_INT(c.ceiling, CHARGE_WALL_MA);
		CHECK_INT(power_charge_code(charge_output(&c)), 4);
		tick_in(&c, 3700, in(ROOM_DK, true));
		CHECK_INT(c.path, POWERD_PATH_ONOFF);
		CHECK_INT(power_charge_code(charge_output(&c)), 4);
		/* A pause keeps it, too. */
		tick(&c, 3700, 3250);
		CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
		tick(&c, 3700, ROOM_DK);
		tick(&c, 3700, ROOM_DK);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		CHECK_INT(power_charge_code(charge_output(&c)), 4);
		/* A new charge at room temperature has no limit again. */
		charge_present(&c, POWER_CHARGER_NONE, true);
		charge_present(&c, POWER_CHARGER_CHARGER, true);
		tick(&c, 3500, ROOM_DK);
		CHECK_INT(power_charge_code(charge_output(&c)), 5);
		tick(&c, 3500, COLD_DK);
		CHECK_INT(power_charge_code(charge_output(&c)), 4);
		tick(&c, 3500, ROOM_DK);
		CHECK_INT(c.path, POWERD_PATH_PULSED);
		CHECK_INT(power_charge_code(charge_output(&c)), 4);
	}
}

static void test_onoff(void) {
	struct charge c;
	plugged_stock(&c);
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
	plugged_stock(&c);
	tick_in(&c, 3700, in(ROOM_DK, true));
	CHECK_INT(c.current, 0);
	tick_in(&c, 4099, in(ROOM_DK, true));
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	CHECK(tick_in(&c, 4201, in(ROOM_DK, true)));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

/* A dedicated channel without a call: on/off below 4100 mV only, with the pulsed path's peak limit
   kept above it and no stretch of the deadline. */
static void test_channel(void) {
	struct charge c;
	struct charge_in i = in(ROOM_DK, false);
	i.channel = i.radio = true;
	plugged_stock(&c);
	tick_in(&c, 3800, in(ROOM_DK, false));
	uint32_t deadline = c.deadline;
	c.duty = 80;
	i.cycle = cycle(4099, 4180);
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.path, POWERD_PATH_ONOFF);
	CHECK_INT(c.current, CHARGE_NO_LIMIT);
	i.cycle = cycle(4100, 4300);
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	CHECK(c.step.peak != 0);
	CHECK(c.duty < 80); /* the duty from before the channel, not a new start */
	CHECK_INT(c.deadline, deadline);
	/* The stepped path stays: a cold board keeps its lower current. */
	i.dk = 2880;
	i.cycle = cycle(3900, 3950);
	charge_tick(&c, &i, now += CHARGE_TICK_MS);
	CHECK_INT(c.path, POWERD_PATH_STEPPED);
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
	/* Reported once (L49): the supply gives nothing until the battery has cooled. */
	CHECK(tick(&c, 3700, tb45 - CHARGE_START_DK));
	CHECK_INT(c.reason, POWERD_CHARGE_TEMPERATURE);
	CHECK(!charge_supplies(c.state, c.reason));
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

struct frozen {
	uint32_t off_ms; /* from the last reading to no current, over all that follows */
	unsigned most;   /* the highest request */
};

/* Nothing measured any more after a cycle at mv: the checks go on with it for ten minutes. */
static struct frozen freeze(struct charge *c, int mv) {
	struct amc_health h;
	struct frozen f = {0};
	uint32_t t = 0;
	struct charge_in i = in(ROOM_DK, false);
	amc_health_init(&h, charge_amc_period(c), t);
	for (int k = 0; k < 120; k++) {
		t += CHARGE_TICK_MS;
		i.q = amc_health(&h, charge_amc_period(c), t);
		i.cycles = c->cycles;
		tick_in(c, mv, i);
		if (charge_output(c) != 0)
			f.off_ms = t + CHARGE_TICK_MS;
		if (charge_output(c) > f.most)
			f.most = charge_output(c);
	}
	return f;
}

static void proven(struct charge *c, unsigned ma) {
	plugged(c);
	tick(c, 3950, ROOM_DK);
	CHECK_INT(c->path, POWERD_PATH_STEADY);
	c->probe.limited = true;
	c->current = c->ceiling = ma;
}

/* No reading any more (fact 83): the pulses go on as the stock's, to "full" by the target that
   falls with Q or to the pause at Q 79. The steady current ends no later at any voltage, and
   nothing raises it. */
static void test_unread(void) {
	uint32_t longest = 0;
	for (int mv = 3900; mv <= CHARGE_OFF_MV; mv += 10) {
		struct charge stock, c;
		plugged_stock(&stock);
		tick(&stock, 3700, ROOM_DK);
		stock.duty = 100;
		tick(&stock, mv, ROOM_DK);
		struct frozen pulses = freeze(&stock, mv);
		CHECK(pulses.off_ms <= 125000);
		/* The pulses' end leads to the steady path, which begins with a reading. */
		plugged(&c);
		tick(&c, 3700, ROOM_DK);
		c.duty = 100;
		tick(&c, mv, ROOM_DK);
		CHECK(freeze(&c, mv).off_ms <= pulses.off_ms);
		for (unsigned ma = 200; ma <= CHARGE_STEADY_MA; ma += CHARGE_STEADY_STEP_MA) {
			proven(&c, ma);
			struct frozen f = freeze(&c, mv);
			CHECK(f.off_ms <= pulses.off_ms);
			CHECK(f.most <= ma);
			CHECK_INT(charge_output(&c), 0);
			if (f.off_ms > longest)
				longest = f.off_ms;
		}
	}
	CHECK(longest >= 115000);
	/* A low battery, too, whose pulses never come to an end by themselves. */
	struct charge c;
	plugged(&c);
	tick(&c, 3700, ROOM_DK);
	tick(&c, 3700, ROOM_DK);
	struct frozen f = freeze(&c, 3700);
	CHECK(f.off_ms >= 115000 && f.off_ms <= 125000);
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_NO_VOLTAGE);
	/* Measured again: back, and with current from the next check on. */
	tick(&c, 3700, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(charge_output(&c), 0);
	tick(&c, 3700, ROOM_DK);
	CHECK(charge_output(&c) != 0);
}

/* In the probe the current isn't known to be limited: none without a reading, no verdict, and the
   probe from its start with the next one. */
static void test_unread_probe(void) {
	static const int readings[] = {3950, 3950, 3998, 3950, 3998, 4078, 4000};
	for (unsigned at = 1; at <= sizeof(readings) / sizeof(readings[0]); at++) {
		struct charge c;
		plugged(&c);
		for (unsigned k = 0; k < at; k++)
			tick(&c, readings[k], ROOM_DK);
		CHECK_INT(c.path, POWERD_PATH_STEADY);
		if (c.probe.limited)
			continue;
		struct charge_in i = in(ROOM_DK, false);
		i.cycles = c.cycles;
		for (int k = 0; k < 10; k++) {
			tick_in(&c, readings[at - 1], i);
			CHECK_INT(charge_output(&c), 0);
			CHECK(!c.probe.unlimited && !c.probe.limited);
			CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		}
		tick(&c, 3950, ROOM_DK);
		CHECK_INT(c.probe.stage, PROBE_LOW);
		CHECK_INT(c.current, CHARGE_STEADY_LOW_MA);
	}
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
   of 4506-4593 mV and rested lows of 4134-4239 mV. The stock's regulator alone (facts 37, 52, 55,
   56) gives 94, 55, 75, 82, 81, 91, 52, 58, 22 and FULL at L 4213, H staying above 4500. With the
   in-pulse limit (D120) the first peak, 226 mV above 4280, ends the pulses at once.
   H above the 4250 mV guard is still not the guard's (fact 36). */
static void test_duty_95_trace(void) {
	static const struct {
		int high, low, duty;
	} log[] = {{4506, 4189, 0}};
	struct charge c;
	plugged_stock(&c);
	tick(&c, 4070, ROOM_DK);
	c.duty = 95;
	c.current = CHARGE_NO_LIMIT;
	for (unsigned k = 0; k < sizeof(log) / sizeof(log[0]); k++) {
		tick_lh(&c, log[k].low, log[k].high);
		CHECK_INT(c.step.duty_after, log[k].duty);
		CHECK_INT(c.step.peak, 3);
		CHECK_INT(c.state,
		        k + 1 < sizeof(log) / sizeof(log[0]) ? POWERD_CHARGE_ACTIVE : POWERD_CHARGE_FULL);
	}
	CHECK_INT(c.last_low, 4189);
	CHECK_INT(c.guard, 0);
}

/* --- The S66's and S65's form (doc/hw/sgold-s66-charging.md) ------------------------------- */

static void plugged_s66(struct charge *c) {
	charge_init_form(c, CHARGE_FORM_S66, 100);
	CHECK(charge_present(c, POWER_CHARGER_CHARGER, true));
	CHECK_INT(c->state, POWERD_CHARGE_WAIT);
	CHECK_INT(c->form, CHARGE_FORM_S66);
	CHECK_INT(charge_output(c), 0);
}

/* Charger in, the pulsed path's ramp up, the cap, the ramp down to full, the restart, out. */
static void test_s66_pulsed(void) {
	struct charge c;
	plugged_s66(&c);
	CHECK(tick_lh(&c, 3700, 3800));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	CHECK_INT(c.duty, CHARGE_S66_DUTY_HALF + CHARGE_S66_DUTY_STEP); /* 50, then the first step */
	CHECK(c.uncapped);
	CHECK_INT(charge_output(&c), CHARGE_NO_LIMIT);
	CHECK_INT(power_charge_code(charge_output(&c)), 5);
	unsigned on, off;
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, CHARGE_PULSE_ON_TICKS);
	CHECK_INT(off, 18); /* 10000 / 55 = 181 ms, 39 ticks, less 21 */
	for (int i = 0; i < 9; i++)
		tick_lh(&c, 3900, 3990);
	CHECK_INT(c.duty, 100); /* below 3950 the duty passes 95 */
	tick_lh(&c, 4100, 4180);
	CHECK_INT(c.duty, 100); /* +1 between 4000 and 4200, at most 100 */
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(off, 0); /* the period isn't longer than the on time: on all the time */
	CHECK(!tick_lh(&c, 4210, 4300));
	CHECK(!c.uncapped);
	CHECK_INT(c.duty, 95);   /* -5 above 4200 */
	tick_lh(&c, 4100, 4290); /* H above 4280 alone lowers it too */
	CHECK_INT(c.duty, 90);
	tick_lh(&c, 4100, 4200);
	CHECK_INT(c.duty, 91);
	int checks = 0;
	while (c.state == POWERD_CHARGE_ACTIVE && checks < 100) {
		tick_lh(&c, 4210, 4300);
		checks++;
	}
	CHECK_INT(checks, 15); /* 91 -> 16 */
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK_INT(c.reason, POWERD_CHARGE_OK);
	CHECK_INT(charge_output(&c), 0);
	CHECK(!tick_lh(&c, 4000, 4000));
	CHECK(tick_lh(&c, 3990, 3999)); /* restart below 4000 */
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	CHECK(tick_lh(&c, 3900, 3990));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK(charge_present(&c, POWER_CHARGER_NONE, true));
	CHECK_INT(c.state, POWERD_CHARGE_NONE);
	CHECK_INT(c.form, CHARGE_FORM_S66);
	CHECK_INT(c.pulse_ms, 100);
	CHECK_INT(charge_output(&c), 0);
	/* Above 4150 nothing starts (so the start's duty 20 for H at 4200 never comes). */
	plugged_s66(&c);
	CHECK(tick_lh(&c, 4100, 4151));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

static void test_s66_off_ticks(void) {
	CHECK_INT(charge_s66_on_ticks(100), 21);
	CHECK_INT(charge_s66_off_ticks(100, 100), 0);
	CHECK_INT(charge_s66_off_ticks(100, 99), 0);
	CHECK_INT(charge_s66_off_ticks(100, 98), 1);
	CHECK_INT(charge_s66_off_ticks(100, 96), 1);
	CHECK_INT(charge_s66_off_ticks(100, 50), 22);
	CHECK_INT(charge_s66_off_ticks(100, 20), 87);
	CHECK_INT(charge_s66_off_ticks(100, 0), 0);
	/* The S65's row: 102 ms. */
	CHECK_INT(charge_s66_on_ticks(102), 22);
	CHECK_INT(charge_s66_off_ticks(102, 100), 0);
	CHECK_INT(charge_s66_off_ticks(102, 50), 22); /* 204 ms, 44 ticks */
	CHECK_INT(charge_s66_off_ticks(102, 20), 88); /* 510 ms, 110 ticks */
	struct charge c;
	charge_init_form(&c, CHARGE_FORM_S66, 102);
	CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
	CHECK_INT(c.pulse_ms, 102);
	tick_lh(&c, 3700, 3800);
	unsigned on, off;
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 22);
	CHECK_INT(off, charge_s66_off_ticks(102, c.duty));
}

/* Outside 20-40 C on the board the SGOLD stocks stay on the pulsed path (tools/re/charge_compare.py,
   "cold board" and "warm board"); only the readings are corrected. */
static void test_sgold_never_stepped(void) {
	for (uint8_t form = CHARGE_FORM_S66; form <= CHARGE_FORM_S65; form++) {
		struct charge c;
		charge_init_form(&c, form, 100);
		CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
		CHECK(tick(&c, 3700, COLD_DK));
		CHECK_INT(c.path, POWERD_PATH_PULSED);
		CHECK_INT(c.duty, 55);
		CHECK_INT(power_charge_code(charge_output(&c)), 5);
		CHECK_INT(c.last_low, 3720);
		tick(&c, 3700, 3170);
		CHECK_INT(c.path, POWERD_PATH_PULSED);
		CHECK_INT(c.duty, 60);
	}
}

/* The S65's regulator (SL65v53 A125CF6C, A125D274): the cap goes by H alone, and the low phase is a
   tick longer than the S66's. The numbers are the stock's own, from charge_compare.py --show. */
static void test_s65_regulator(void) {
	struct charge c;
	unsigned on, off;
	charge_init_form(&c, CHARGE_FORM_S65, 102);
	CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
	tick_lh(&c, 3700, 3800);
	CHECK_INT(c.duty, 55);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 22);
	CHECK_INT(off, 19); /* 87.7 ms low in the stock's trace */
	for (int i = 0; i < 9; i++)
		tick_lh(&c, 4100, 4190); /* never below 3950: the S66's cap would hold */
	CHECK_INT(c.duty, 64);
	c.duty = 95;
	tick_lh(&c, 4100, 4190);
	CHECK_INT(c.duty, 96);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(off, 0); /* the period is the pulse: steady */
	tick_lh(&c, 4100, 4200);
	CHECK_INT(c.duty, 95);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(off, 2);
	c.duty = 100;
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(off, 0);
}

/* On-off between its thresholds the stocks don't touch the line. */
static void test_sgold_onoff_keep(void) {
	struct charge c;
	plugged_s66(&c);
	tick_in(&c, 4000, in(ROOM_DK, true));
	CHECK_INT(c.path, POWERD_PATH_ONOFF);
	CHECK(c.keep);
	tick_in(&c, 3900, in(ROOM_DK, true));
	CHECK(!c.keep);
	tick_in(&c, 4000, in(ROOM_DK, true));
	CHECK(c.keep);
	tick(&c, 4000, ROOM_DK);
	CHECK(!c.keep);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
}

/* On-off (in a call): the on threshold lowered by the board's distance below 2980 dK. */
static void test_s66_onoff(void) {
	struct charge c;
	plugged_s66(&c);
	CHECK(tick_in(&c, 3700, in(2930, true)));
	CHECK_INT(c.path, POWERD_PATH_ONOFF);
	CHECK_INT(charge_output(&c), CHARGE_NO_LIMIT);
	CHECK(!tick_in(&c, 3910, in(2930, true))); /* 3950 - 50: kept on */
	CHECK(tick_in(&c, 4201, in(2930, true)));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	plugged_s66(&c);
	struct charge_in i = in(2930, true);
	now += CHARGE_TICK_MS;
	i.cycle = cycle(3910, 4250); /* no current at the start */
	charge_tick(&c, &i, now);
	CHECK_INT(c.state, POWERD_CHARGE_FULL); /* not below 3900: nothing to switch on */
}

/* A pause ends the charge: back to waiting, and charging again only below 4000 mV. */
static void test_s66_pause(void) {
	struct charge c;
	plugged_s66(&c);
	tick(&c, 3800, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK(tick(&c, 3800, 3300)); /* the battery at 3270: above 3180 */
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_TEMPERATURE);
	CHECK_INT(charge_output(&c), 0);
	CHECK(c.hold);
	CHECK(!tick(&c, 3800, 3200)); /* 3170 + 50 hysteresis: still out */
	CHECK(tick(&c, 4050, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	CHECK(!tick(&c, 4050, ROOM_DK)); /* held: not below 4000 */
	CHECK_INT(charge_output(&c), 0);
	CHECK(tick(&c, 3990, ROOM_DK));
	CHECK(!c.hold);
	CHECK(tick(&c, 3990, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	/* No battery reading, then no temperature: no current, and held again. */
	struct charge_in i = in(ROOM_DK, false);
	now += CHARGE_TICK_MS;
	i.cycle = cycle(-1, -1);
	CHECK(charge_tick(&c, &i, now));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_NO_VOLTAGE);
	CHECK_INT(charge_output(&c), 0);
	i = in(ROOM_DK, false);
	i.temp_ok = false;
	CHECK(tick_in(&c, 3800, i));
	CHECK_INT(c.reason, POWERD_CHARGE_NO_TEMPERATURE);
	CHECK_INT(charge_output(&c), 0);
	CHECK(tick(&c, 3800, ROOM_DK)); /* both back: waiting, held */
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	CHECK(c.hold);
	/* No temperature before any start: no current either. */
	plugged_s66(&c);
	CHECK(tick_in(&c, 3700, i));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(charge_output(&c), 0);
}

/* The sampler stops: the last cycle's values must not go on charging the battery. */
static void test_sgold_stale(void) {
	struct charge c;
	plugged_s66(&c);
	struct charge_in i = in(ROOM_DK, false);
	tick_in(&c, 3800, i);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	for (int k = 1; k < CHARGE_STALE_CHECKS; k++) {
		tick_in(&c, 3800, i);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	}
	CHECK(tick_in(&c, 3800, i));
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(c.reason, POWERD_CHARGE_NO_VOLTAGE);
	CHECK_INT(charge_output(&c), 0);
	for (int k = 0; k < 20; k++)
		tick_in(&c, 3800, i);
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	CHECK_INT(charge_output(&c), 0);
	tick(&c, 3800, ROOM_DK); /* a new cycle: waiting, then charging as after any pause */
	CHECK_INT(c.state, POWERD_CHARGE_WAIT);
	tick(&c, 3800, ROOM_DK);
	tick(&c, 3800, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	/* Full: its cycles are 30 s long, so checks without a new one are normal. */
	c.duty = CHARGE_DUTY_FULL;
	tick_lh(&c, 4210, 4210);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	i = in(ROOM_DK, false);
	for (int k = 0; k < 7; k++)
		tick_in(&c, 4150, i);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

/* The guard (FW89: in every state) and the deadline. */
static void test_s66_limits(void) {
	struct charge c;
	plugged_s66(&c);
	tick(&c, 4100, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	for (unsigned k = 0; k < CHARGE_GUARD_COUNT; k++)
		tick_lh(&c, 4251, 4251); /* the duty falls to full meanwhile; the guard goes on */
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK(tick_lh(&c, 4251, 4251));
	CHECK_INT(c.state, POWERD_CHARGE_FAULT);
	CHECK_INT(c.reason, POWERD_CHARGE_OVERVOLTAGE);
	CHECK_INT(charge_output(&c), 0);
	CHECK(!tick_lh(&c, 3700, 3700)); /* latched until the charger is out */
	plugged_s66(&c);
	tick_lh(&c, 4100, 4140);
	for (unsigned k = 1; k < CHARGE_DEADLINE_TICKS; k++)
		tick_lh(&c, 4100, 4140); /* the duty stays at the cap: never full */
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.duty, CHARGE_DUTY_CAP);
	CHECK(tick_lh(&c, 4100, 4140));
	CHECK_INT(c.state, POWERD_CHARGE_FAULT);
	CHECK_INT(c.reason, POWERD_CHARGE_TIMEOUT);
	CHECK_INT(charge_output(&c), 0);
	/* USB is refused where the phone doesn't take it. */
	charge_init_form(&c, CHARGE_FORM_S66, 100);
	CHECK(charge_present(&c, POWER_CHARGER_USB, false));
	CHECK_INT(c.reason, POWERD_CHARGE_UNSUPPORTED);
	CHECK(!tick(&c, 3500, ROOM_DK));
	CHECK_INT(charge_output(&c), 0);
	/* Else class 2's 400 mA without pulses, 100 mA a check down above 4200 mV, full at 0. */
	for (int form = CHARGE_FORM_S66; form <= CHARGE_FORM_S65; form++) {
		unsigned on, off;
		charge_init_form(&c, (uint8_t)form, 102);
		CHECK(charge_present(&c, POWER_CHARGER_USB, true));
		CHECK_INT(c.state, POWERD_CHARGE_WAIT);
		CHECK_INT(charge_output(&c), 0);
		CHECK(tick(&c, 3700, ROOM_DK));
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		CHECK_INT(c.path, POWERD_PATH_STEPPED);
		CHECK_INT(charge_output(&c), CHARGE_USB_MA);
		charge_pulse_ticks(&c, &on, &off);
		CHECK(!on && !off);
		tick(&c, 4150, ROOM_DK);
		CHECK_INT(charge_output(&c), CHARGE_USB_MA);
		tick(&c, 4210, ROOM_DK);
		CHECK_INT(charge_output(&c), 300);
		tick(&c, 4210, ROOM_DK);
		CHECK_INT(charge_output(&c), 200);
		tick(&c, 4210, ROOM_DK);
		CHECK_INT(charge_output(&c), 0);
		CHECK_INT(c.state, POWERD_CHARGE_FULL);
		/* A hot battery pauses it, and a wall charger begins again with pulses. */
		charge_init_form(&c, (uint8_t)form, 102);
		charge_present(&c, POWER_CHARGER_USB, true);
		tick(&c, 3700, ROOM_DK);
		tick(&c, 3700, CHARGE_TB_MAX_DK + CHARGE_TB_OFFSET_DK);
		CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
		CHECK_INT(charge_output(&c), 0);
		CHECK(charge_present(&c, POWER_CHARGER_CHARGER, true));
		tick(&c, 3700, ROOM_DK);
		CHECK_INT(c.path, POWERD_PATH_PULSED);
		CHECK_INT(charge_output(&c), CHARGE_NO_LIMIT);
	}
}

/* The supply's settle time (fact 76): the PMIC's USB bit for a moment while a plug comes out
   (the owner's EL71, 2026-12-07 01:31:18: "usb" then "none" in the same millisecond) is never
   reported; a charger is reported after 397 ms; its going at once. */
static void test_charger_settle(void) {
	struct charger_settle s;
	charger_settle_init(&s, POWER_CHARGER_CHARGER);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_USB, 1000), POWER_CHARGER_CHARGER);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_NONE, 1000), POWER_CHARGER_NONE);
	CHECK_INT(charger_settle_wait_ms(&s, 1000), UINT32_MAX);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_CHARGER, 4000), POWER_CHARGER_NONE);
	CHECK_INT(charger_settle_wait_ms(&s, 4000), CHARGER_SETTLE_MS);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_CHARGER, 4000 + CHARGER_SETTLE_MS - 1),
	        POWER_CHARGER_NONE);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_CHARGER, 4000 + CHARGER_SETTLE_MS),
	        POWER_CHARGER_CHARGER);
	CHECK_INT(charger_settle_wait_ms(&s, 4000 + CHARGER_SETTLE_MS), UINT32_MAX);
	/* A "none" event and the charger back before powerd looks (the E71 log of 2026-12-19, charging.md
	   fact 77): reported as none, and the charger only after its 397 ms. */
	charger_settle_init(&s, POWER_CHARGER_CHARGER);
	CHECK_INT(charger_settle_events(&s, false, POWER_CHARGER_CHARGER, 100), POWER_CHARGER_CHARGER);
	CHECK_INT(charger_settle_events(&s, true, POWER_CHARGER_CHARGER, 200), POWER_CHARGER_NONE);
	CHECK_INT(charger_settle_events(&s, false, POWER_CHARGER_CHARGER, 200 + CHARGER_SETTLE_MS - 1),
	        POWER_CHARGER_NONE);
	CHECK_INT(charger_settle_events(&s, false, POWER_CHARGER_CHARGER, 200 + CHARGER_SETTLE_MS),
	        POWER_CHARGER_CHARGER);
	/* A bounce on the way in starts the time again. */
	charger_settle_init(&s, POWER_CHARGER_NONE);
	charger_settle(&s, POWER_CHARGER_CHARGER, 0);
	charger_settle(&s, POWER_CHARGER_NONE, 200);
	charger_settle(&s, POWER_CHARGER_CHARGER, 300);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_CHARGER, 600), POWER_CHARGER_NONE);
	CHECK_INT(charger_settle(&s, POWER_CHARGER_CHARGER, 300 + CHARGER_SETTLE_MS),
	        POWER_CHARGER_CHARGER);
}

/* An hour of a full battery's cycle (full, wait, active, as an EL71 logs it once a minute): few
 * lines; a pause, a fault and a refused request always, with their details (D143). */
static void test_report(void) {
	struct charge_report r = {0};
	struct charge c = {.state = POWERD_CHARGE_WAIT, .last_high = 4000, .last_low = 3960};
	unsigned lines = 0, sums = 0;
	uint32_t t = 0;
	CHECK(charge_report(&r, &c, 0, false, t) == CHARGE_REPORT_STATE);
	for (unsigned i = 1; i <= 720; i++) {
		static const uint8_t cycle[12] = {3, 3, 3, 3, 3, 3, 3, 1, 2, 2, 2, 2};
		t += CHARGE_TICK_MS;
		c.state = cycle[i % 12];
		c.step.peak = i % 12 == 11 ? 3 : 0;
		c.last_high = i % 12 == 11 ? 4355 : 4000;
		unsigned what = charge_report(&r, &c, 0, true, t);
		CHECK(!(what & CHARGE_REPORT_DETAIL));
		lines += !!(what & CHARGE_REPORT_STATE) + !!(what & CHARGE_REPORT_PEAK);
		if (what & CHARGE_REPORT_SUM) {
			CHECK(r.checks == 120 && r.peaks == 10 && r.changes >= 29);
			CHECK(r.high == 4355 && r.low == 3960);
			sums++;
			charge_report_next(&r, t);
		}
	}
	CHECK(sums == 6);
	CHECK(lines <= 4 * 6);
	const unsigned both = CHARGE_REPORT_STATE | CHARGE_REPORT_DETAIL;
	for (int i = 0; i < 2; i++) {
		c.step.peak = 0;
		c.state = POWERD_CHARGE_INHIBITED;
		c.reason = POWERD_CHARGE_TEMPERATURE;
		CHECK(charge_report(&r, &c, 0, true, t) == both);
		CHECK(charge_report(&r, &c, 0, true, t) == 0);
		c.state = POWERD_CHARGE_ACTIVE;
		c.reason = POWERD_CHARGE_OK;
		charge_report(&r, &c, 0, true, t);
	}
	CHECK(charge_report(&r, &c, -5, true, t) == both);
	c.state = POWERD_CHARGE_NONE;
	CHECK(charge_report(&r, &c, 0, false, t) == CHARGE_REPORT_STATE);
	c.state = POWERD_CHARGE_WAIT;
	CHECK(charge_report(&r, &c, 0, false, t) == CHARGE_REPORT_STATE);
}

static void test_check_due(void) {
	struct charge c = {.state = POWERD_CHARGE_FULL};
	uint8_t state = 0;
	uint32_t last = 0;
	CHECK(charge_check_due(&c, &state, &last, 5000));
	CHECK(!charge_check_due(&c, &state, &last, 10000));
	CHECK(charge_check_due(&c, &state, &last, 65000));
	c.step.duty_after = 5;
	CHECK(charge_check_due(&c, &state, &last, 70000));
}

/* --- The steady path (D208) ---------------------------------------------------------------- */

static unsigned code_now(struct charge *c) {
	return power_charge_code(charge_output(c));
}

/* Readings and the code each one leads to; 0 mV ends the list. */
struct step {
	int mv, code;
};

static void steps(struct charge *c, const struct step *s) {
	for (; s->mv; s++) {
		tick(c, s->mv, ROOM_DK);
		CHECK_INT(code_now(c), s->code);
	}
}

/* From a check at REST without current through the probe on a phone that limits the current: no
   current and 150 mA twice, then 400. */
static void probed(struct charge *c, int rest) {
	CHECK_INT(c->path, POWERD_PATH_STEADY);
	CHECK_INT(code_now(c), 0);
	steps(c, (const struct step[]){{rest, 2}, {rest + 48, 0}, {rest, 2}, {rest + 48, 4}, {0}});
	CHECK(!c->probe.limited);
	tick(c, rest + 128, ROOM_DK);
	CHECK(c->probe.limited && !c->probe.unlimited && !c->probe.held);
}

/* The owner's S75 of 2026-12-26: at 21:47 the in-pulse limit ended the charge with the battery at
   3919 mV at rest, and again after every restart. */
static void test_steady_owner(void) {
	struct charge c;
	unsigned on, off;
	plugged(&c);
	tick(&c, 3703, ROOM_DK);
	c.duty = 95;
	tick_lh(&c, 3897, 4274); /* below the limit: the pulses go on */
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	tick_lh(&c, 3900, 4283); /* 21:33, the limit's first act */
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	charge_pulse_ticks(&c, &on, &off);
	CHECK_INT(on, 0);
	probed(&c, 3905);
	CHECK_INT(code_now(&c), 4);
	/* H from the pulses before the change isn't held against the first checks. */
	plugged(&c);
	tick(&c, 3703, ROOM_DK);
	tick_lh(&c, 3954, 4286);
	tick_lh(&c, 3957, 4304);
	CHECK_INT(code_now(&c), 2);

	/* The wait's readings after the first end, 3924/3919: no pulse at all. */
	plugged(&c);
	tick_lh(&c, 3919, 3924);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	probed(&c, 3919);
	/* 3899: the pulses. */
	plugged(&c);
	tick(&c, CHARGE_STEADY_START_MV - 1, ROOM_DK);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	/* The S66 form has no steady path. */
	charge_init_form(&c, CHARGE_FORM_S66, 100);
	charge_present(&c, POWER_CHARGER_CHARGER, true);
	tick_lh(&c, 3919, 3924);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	tick_lh(&c, 3954, 4400);
	CHECK(c.path != POWERD_PATH_STEADY);
}

/* Codes 4, 3, 2 and off above 4200 mV (or H above the limit), never up again; then full until
   below 4000 mV, and a top-up without a second probe. */
static void test_steady_steps(void) {
	struct charge c;
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	probed(&c, 3950);
	CHECK_INT(charge_lift_mv(&c), 128);
	CHECK(!tick(&c, 4200, ROOM_DK));
	CHECK_INT(code_now(&c), 4);
	CHECK(tick(&c, 4201, ROOM_DK));
	CHECK_INT(code_now(&c), 3);
	CHECK_INT(charge_lift_mv(&c), 96);
	CHECK(!tick(&c, 4050, ROOM_DK)); /* the phone's own load: not back to code 4 */
	CHECK_INT(code_now(&c), 3);
	CHECK(tick_lh(&c, 4150, 4281));
	CHECK_INT(code_now(&c), 2);
	CHECK(!tick(&c, 4199, ROOM_DK));
	CHECK(tick(&c, 4201, ROOM_DK));
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK_INT(code_now(&c), 0);
	CHECK_INT(charge_lift_mv(&c), DISPLAY_LIFT_MV);
	for (unsigned i = 0; i < CHARGE_FUTILE_FULL_TICKS; i++)
		CHECK(!tick(&c, 4140 - (int)i / 3, ROOM_DK));
	CHECK(tick(&c, 3999, ROOM_DK));
	CHECK_INT(c.restart, 0);
	tick(&c, 3999, ROOM_DK);
	CHECK_INT(c.path, POWERD_PATH_STEADY);
	steps(&c, (const struct step[]){
	                  {3999, 2}, {4047, 0}, {3999, 2}, {4047, 4}, {4127, 4}, {4130, 4}, {0}});
	/* The regulator's own end takes the same way, from a cold board's path and a call too. */
	static const struct {
		int dk;
		bool busy;
		uint8_t path;
	} ends[] = {{ROOM_DK, false, POWERD_PATH_PULSED}, {COLD_DK, false, POWERD_PATH_STEPPED},
	        {HOT_DK, false, POWERD_PATH_STEPPED}, {ROOM_DK, true, POWERD_PATH_ONOFF}};
	for (unsigned k = 0; k < sizeof(ends) / sizeof(ends[0]); k++) {
		plugged(&c);
		tick_in(&c, 3700, in(ends[k].dk, ends[k].busy));
		tick_in(&c, 3750, in(ends[k].dk, ends[k].busy));
		CHECK_INT(c.path, ends[k].path);
		for (int i = 0; i < 9 && c.path != POWERD_PATH_STEADY; i++)
			tick_in(&c, 4215, in(ends[k].dk, ends[k].busy));
		CHECK_INT(c.path, POWERD_PATH_STEADY);
		CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
		/* And it stays, whatever the board and the calls do. */
		for (int i = 0; i < 2; i++) {
			tick_in(&c, 4000, in(COLD_DK, false));
			tick_in(&c, 4040, in(ROOM_DK, true));
		}
		tick_in(&c, 4120, in(HOT_DK, false));
		CHECK_INT(c.path, POWERD_PATH_STEADY);
		CHECK_INT(code_now(&c), 4);
	}
}

/* A PMIC that doesn't keep to the programmed current. */
static void test_steady_unlimited(void) {
	struct charge c;
	/* 0.32 ohm: 150 mA lifts L by 205 mV, four times. */
	static const struct step own[] = {
	        {3905, 2}, {4110, 0}, {3905, 2}, {4111, 0}, {3906, 2}, {4112, 0}, {3907, 2}, {0}};
	/* The pulses' peak brought the steady path: they go on where the steady path had cut in, now
	   with the in-pulse limit alone. */
	plugged(&c);
	tick(&c, 3703, ROOM_DK);
	c.duty = 60;
	tick_lh(&c, 3900, 4283);
	steps(&c, own);
	CHECK(!c.probe.unlimited);
	tick(&c, 4112, ROOM_DK);
	CHECK(c.probe.unlimited && !c.probe.limited);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	c.duty = 60;
	tick_lh(&c, 3900, 4283);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	c.duty = 25;
	tick_lh(&c, 3900, 4283);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* The restart is the stock's, without the hold-off, and with pulses at any voltage. */
	c.ticks = 3;
	CHECK(!tick(&c, 4000, ROOM_DK));
	CHECK(tick(&c, 3999, ROOM_DK));
	CHECK_INT(c.restart, 0);
	tick(&c, 3999, ROOM_DK);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	c.duty = 25;
	tick_lh(&c, 3900, 4283);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* The next plug-in tries again. */
	charge_present(&c, POWER_CHARGER_NONE, true);
	charge_present(&c, POWER_CHARGER_CHARGER, true);
	tick(&c, 3950, ROOM_DK);
	probed(&c, 3950);

	/* The pulses had come to their end: the charge is over. */
	plugged(&c);
	tick(&c, 3850, ROOM_DK);
	c.duty = 25;
	tick_lh(&c, 4215, 4275);
	CHECK_INT(c.path, POWERD_PATH_STEADY);
	steps(&c, own);
	tick(&c, 4112, ROOM_DK);
	CHECK(c.probe.unlimited);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* No pulses before: they come now, in the time the charge has left. */
	plugged(&c);
	tick(&c, 3905, ROOM_DK);
	steps(&c, own);
	tick(&c, 4112, ROOM_DK);
	CHECK(c.probe.unlimited);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	CHECK_INT(c.duty, CHARGE_DUTY_START);
	CHECK_INT(code_now(&c), 0);
	CHECK_INT(c.ticks, 8);
	CHECK_INT(c.deadline, CHARGE_DEADLINE_TICKS);
	tick(&c, 3910, ROOM_DK);
	CHECK_INT(code_now(&c), 5);
	c.duty = 25;
	tick_lh(&c, 3900, 4283);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* The verdict in the check that finds the board too hot: no second probe after the pause. */
	plugged(&c);
	tick(&c, 3703, ROOM_DK);
	c.duty = 60;
	tick_lh(&c, 3900, 4283);
	steps(&c, own);
	tick(&c, 4040, 3300); /* read low on a hot board; corrected up */
	CHECK(c.probe.unlimited);
	CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
	tick(&c, 3905, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	tick(&c, 3905, ROOM_DK); /* a hot board's path until then */
	CHECK_INT(c.path, POWERD_PATH_PULSED);
	/* At 150 mA above 4200 mV that check is the end. */
	plugged(&c);
	tick(&c, 4130, ROOM_DK);
	steps(&c, (const struct step[]){{4130, 2}, {0}});
	tick(&c, 4202, 3300);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* Limited at the plug-in, not any more at the top-up: the later verdict counts. */
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	probed(&c, 3950);
	tick(&c, 4201, ROOM_DK);
	tick(&c, 4201, ROOM_DK);
	tick(&c, 4201, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	c.ticks = CHARGE_FUTILE_TICKS;
	tick(&c, 3990, ROOM_DK);
	tick(&c, 3950, ROOM_DK);
	CHECK_INT(c.path, POWERD_PATH_STEADY);
	steps(&c, (const struct step[]){{3950, 2}, {4300, 0}, {0}});
	CHECK(c.probe.unlimited && !c.probe.limited);

	/* 0.6 ohm near full: 4490 mV isn't tried twice, and pulses would go higher still. */
	plugged(&c);
	tick(&c, 4100, ROOM_DK);
	steps(&c, (const struct step[]){{4100, 2}, {4490, 0}, {0}});
	CHECK(c.probe.unlimited);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);

	/* 0.2 ohm: 130 mV at 150 mA could be a worn battery's; code 4 gives no more, four times. */
	plugged(&c);
	tick(&c, 3910, ROOM_DK);
	steps(&c, (const struct step[]){{3910, 2}, {4010, 0}, {3910, 2}, {4010, 4}, {4012, 2},
	                  {4010, 4}, {4011, 2}, {4010, 4}, {4012, 2}, {4012, 4}, {0}});
	CHECK(!c.probe.unlimited);
	tick(&c, 4011, ROOM_DK);
	CHECK(c.probe.unlimited);

	/* One odd reading (the screen's light, a call's bursts) isn't the verdict, at either step. */
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	steps(&c, (const struct step[]){{3750, 2}, {3998, 0}, {3950, 2}, {3998, 4}, {4078, 4}, {0}});
	CHECK(c.probe.limited);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	/* On the way back, too. */
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	steps(&c, (const struct step[]){
	                  {3950, 2}, {3998, 0}, {3950, 2}, {4040, 4}, {4060, 2}, {3999, 4}, {0}});
	CHECK(c.probe.limited);
	/* A weak charger's 150 mA gives the same at both steps: too little to matter. */
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	steps(&c, (const struct step[]){{3950, 2}, {3998, 0}, {3950, 2}, {3998, 4}, {3999, 4}, {0}});
	CHECK(c.probe.limited);
}

/* The check comes before its time once the probe's current has lifted a whole cycle over 4280 mV.
 */
static void test_steady_early(void) {
	struct charge c;
	const struct amc_cycle at = cycle(4280, 4490), over = cycle(4281, 4490);
	struct amc_cycle mixed = cycle(4100, 4490); /* it began before the current */
	plugged(&c);
	CHECK(!charge_early(&c, &over, false));
	tick(&c, 4100, ROOM_DK);
	CHECK(!charge_early(&c, &over, false)); /* no current */
	tick(&c, 4100, ROOM_DK);
	CHECK_INT(code_now(&c), 2);
	CHECK(charge_early(&c, &over, false));
	CHECK(!charge_early(&c, &at, false));
	CHECK(!charge_early(&c, &mixed, false));
	/* With the radio on the lowest sample with the current on is L, as in the check itself. */
	mixed.pulse_low = 4481;
	CHECK(charge_early(&c, &mixed, true));
	CHECK(!charge_early(&c, &mixed, false));
	tick(&c, 4490, ROOM_DK);
	CHECK(c.probe.unlimited);
	CHECK(!charge_early(&c, &over, false));
	/* 400 mA, too; not once the probe is over, nor in the pulses. */
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	steps(&c, (const struct step[]){{3950, 2}, {3998, 0}, {3950, 2}, {3998, 4}, {0}});
	CHECK(charge_early(&c, &over, false));
	tick(&c, 4078, ROOM_DK);
	CHECK(!charge_early(&c, &over, false));
	plugged_stock(&c);
	tick(&c, 3700, ROOM_DK);
	tick(&c, 3700, ROOM_DK);
	CHECK(!charge_early(&c, &over, false));
}

/* 0.6 ohm at 4100 mV: 400 mA would be 4340. 150 stay, and are looked at again ten minutes later. */
static void test_steady_held(void) {
	struct charge c;
	plugged(&c);
	tick(&c, 4100, ROOM_DK);
	steps(&c, (const struct step[]){{4100, 2}, {4190, 0}, {4100, 2}, {4190, 2}, {0}});
	CHECK(c.probe.held && !c.probe.limited && !c.probe.unlimited);
	CHECK_INT(charge_lift_mv(&c), 120);
	for (unsigned i = 1; i < CHARGE_HOLD_TICKS; i++)
		CHECK(!tick(&c, 4050, ROOM_DK)); /* the phone's load: not up by it */
	CHECK_INT(code_now(&c), 2);
	tick(&c, 4050, ROOM_DK);
	CHECK_INT(code_now(&c), 0);
	/* It was the load: now it may. */
	steps(&c, (const struct step[]){{4000, 2}, {4048, 0}, {4000, 2}, {4048, 4}, {4128, 4}, {0}});
	CHECK(c.probe.limited && !c.probe.held);
	/* Held to the end: off from 150 mA. */
	plugged(&c);
	tick(&c, 4100, ROOM_DK);
	steps(&c, (const struct step[]){{4100, 2}, {4190, 0}, {4100, 2}, {4190, 2}, {4201, 0}, {0}});
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	/* Held or not, 150 mA above 4200 mV is the end. */
	plugged(&c);
	tick(&c, 4130, ROOM_DK);
	steps(&c, (const struct step[]){{4130, 2}, {4202, 0}, {0}});
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
}

/* Load changes of 250 to 400 mA from one check to the next, against the wrong verdict; and a
   current that is ignored must still be found. */
static void test_steady_noise(void) {
	enum {
		RUNS = 4000
	};
	static const double ohms[] = {0.3, 0.45, 0.6, 1.0};
	uint32_t seed = 1;
	for (int ignored = 0; ignored < 2; ignored++) {
		for (unsigned k = 0; k < sizeof(ohms) / sizeof(ohms[0]); k++) {
			int unlimited = 0, worst = 0;
			for (int n = 0; n < RUNS; n++) {
				static const int prog[] = {0, 75, 150, 300, 400, 650};
				struct charge c;
				plugged(&c);
				tick(&c, 3950, ROOM_DK);
				seed = seed * 1103515245u + 12345u;
				double heavy = 250 + (seed >> 16) % 151;
				for (int i = 0; i < 20 && c.path == POWERD_PATH_STEADY; i++) {
					seed = seed * 1103515245u + 12345u;
					bool on = !ignored && (seed >> 16) % 10 < 5;
					unsigned code = code_now(&c);
					double ma = code && ignored ? 650 : prog[code];
					int mv = (int)(3950 + (ma - (on ? heavy : 0)) * ohms[k]);
					worst = mv > worst && !ignored ? mv : worst;
					tick(&c, mv, ROOM_DK);
				}
				unlimited += c.probe.unlimited;
			}
			printf("%.2f ohm, %s: not limited in %d of %d, L at most %d\n", ohms[k],
			        ignored ? "current ignored" : "load changes", unlimited, RUNS, worst);
			CHECK(ignored ? unlimited == RUNS : unlimited < RUNS / 100);
			CHECK(worst <= 4350);
		}
	}
}

/* The hold-off however slowly the voltage falls; none after a charge that was worth it. */
static void test_steady_hold_off(void) {
	struct charge c;
	for (int minutes = 0; minutes <= 40; minutes += 5) {
		plugged(&c);
		tick(&c, 4130, ROOM_DK);
		steps(&c, (const struct step[]){{4130, 2}, {4202, 0}, {0}});
		for (int i = 0; i < minutes * 12; i++)
			CHECK(!tick(&c, 4010, ROOM_DK));
		CHECK_INT(tick(&c, 3999, ROOM_DK), minutes >= 30);
		CHECK_INT(c.restart, minutes >= 30 ? 0 : 3999 - CHARGE_FUTILE_DROP_MV);
	}
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	probed(&c, 3950);
	for (unsigned i = 0; i < CHARGE_FUTILE_TICKS; i++)
		tick(&c, 4150, ROOM_DK);
	for (int i = 0; i < 3; i++)
		tick(&c, 4201, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_FULL);
	CHECK(tick(&c, 3999, ROOM_DK));
}

/* Every guard at every step of the path: the charger out, a hot battery, lost readings, a refused
   request, the time limit, the overvoltage guard. */
static void test_steady_guards(void) {
	static const int readings[] = {
	        3950, 3950, 3998, 3950, 3998, 4078, 4100, 4201, 4150, 4201, 4150};
	enum {
		OUT,
		HOT,
		NO_TEMP,
		NO_VOLTAGE,
		REFUSED,
		TIME,
		GUARDS
	};
	for (unsigned n = 1; n <= sizeof(readings) / sizeof(readings[0]); n++) {
		for (int guard = 0; guard < GUARDS; guard++) {
			struct charge c;
			struct charge_in i = in(ROOM_DK, false);
			plugged(&c);
			for (unsigned k = 0; k < n; k++)
				tick(&c, readings[k], ROOM_DK);
			CHECK_INT(c.path, POWERD_PATH_STEADY);
			i.cycle = cycle(4000, 4000);
			switch (guard) {
				case OUT:
					CHECK(charge_present(&c, POWER_CHARGER_NONE, true));
					CHECK_INT(c.state, POWERD_CHARGE_NONE);
					CHECK(!c.probe.stage && !c.probe.limited);
					break;
				case HOT:
					i.dk = 3250;
					break;
				case NO_TEMP:
					i.temp_ok = false;
					break;
				case NO_VOLTAGE:
					i.cycle.low = i.cycle.high = -1;
					break;
				case REFUSED:
					charge_fault(&c, POWERD_CHARGE_REFUSED);
					CHECK_INT(c.state, POWERD_CHARGE_FAULT);
					break;
				default:
					c.ticks = c.deadline;
					break;
			}
			if (guard != OUT)
				charge_tick(&c, &i, now += CHARGE_TICK_MS);
			if (guard == TIME) {
				CHECK_INT(c.state, POWERD_CHARGE_FAULT);
				CHECK_INT(c.reason, POWERD_CHARGE_TIMEOUT);
			}
			CHECK_INT(charge_output(&c), 0);
			if (guard != HOT && guard != NO_TEMP && guard != NO_VOLTAGE)
				continue;
			CHECK_INT(c.state, POWERD_CHARGE_INHIBITED);
			/* Back: one more check without current, then the probe from its start. */
			tick(&c, 4000, ROOM_DK);
			CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
			CHECK_INT(charge_output(&c), 0);
			tick(&c, 4000, ROOM_DK);
			CHECK_INT(c.path, POWERD_PATH_STEADY);
			CHECK_INT(charge_output(&c), CHARGE_STEADY_LOW_MA);
			CHECK_INT(c.probe.stage, PROBE_LOW);
			for (int k = 0; k < 6; k++)
				tick(&c, 4040 + k, ROOM_DK);
			CHECK(charge_output(&c) <= CHARGE_STEADY_MA);
		}
	}
	/* L above 4250 for more than 10 checks, wherever it comes from. */
	struct charge c;
	plugged(&c);
	tick(&c, 3950, ROOM_DK);
	for (int i = 0; i <= CHARGE_GUARD_COUNT; i++)
		tick(&c, 4260, ROOM_DK);
	CHECK_INT(c.state, POWERD_CHARGE_FAULT);
	CHECK_INT(c.reason, POWERD_CHARGE_OVERVOLTAGE);
}

/* --- Whole charges on a battery model ------------------------------------------------------ */

/* Fitted to the S75's log of 2026-12-26 (doc/hw/charging.md fact 81): the PMIC's own current is
   650 mA; it lifts the voltage by 350 mV at a pulse's start, by 205 for good; a programmed one by
   0.32 mV per mA. K scales the lift: 1.42 is the EL71 pack of fact 81. */
struct pack {
	double soc, k, pol;
	int mah, load;
	bool ignored, stock; /* stock: without the steady path */
};
struct run {
	int fulls, starts, lines;
	double full_min, full_mv, rest_mv;
	int steady_high, pulse_high;
	int seen, flips, falls, shown;
	double soc;
};

static double pack_mv(double soc) {
	static const double curve[][2] = {{0, 3452}, {4.3, 3649}, {10, 3681}, {20, 3738}, {30, 3771},
	        {40, 3786}, {50, 3812}, {55.7, 3839}, {70, 3920}, {82.9, 3999}, {100, 4139},
	        {120, 4303}};
	for (unsigned k = 1; k < sizeof(curve) / sizeof(curve[0]); k++)
		if (soc <= curve[k][0])
			return curve[k - 1][1] + (curve[k][1] - curve[k - 1][1]) * (soc - curve[k - 1][0]) /
			                                 (curve[k][0] - curve[k - 1][0]);
	return 4303;
}

static struct run charge_run(struct pack p, int minutes, int dk, int busy_from, int busy_to) {
	struct run r = {.seen = POWERD_CHARGE_ACTIVE};
	struct charge c;
	struct charge_end e = {0};
	struct charge_report report = {0};
	if (p.stock)
		plugged_stock(&c);
	else
		plugged(&c);
	uint8_t was = c.state;
	int pulses_before = 0, since_full = 0;
	for (int t = 0; t < minutes * 12; t++) {
		unsigned ma = charge_output(&c), on, off;
		charge_pulse_ticks(&c, &on, &off);
		bool pulses = on != 0, own = ma >= 500 || p.ignored;
		double duty = pulses && on ? (double)on / (on + off) : 1;
		double base = pack_mv(p.soc) + p.pol, avg = 0, high = base, low = base;
		static const int prog[] = {0, 75, 150, 300, 400, 650};
		if (ma) {
			double flow = own ? 650 : prog[power_charge_code(ma)];
			avg = flow * duty;
			high = base + p.k * (pulses ? 350 : own ? 205 : 0.32 * flow);
			low = pulses && off ? base : high;
			if (!pulses && own && pulses_before)
				high = base + p.k * 350;
		}
		pulses_before = pulses;
		if (pulses && high > r.pulse_high)
			r.pulse_high = (int)high;
		if (c.path == POWERD_PATH_STEADY && ma && high > r.steady_high)
			r.steady_high = (int)high;
		p.soc += (avg - p.load) * 5 / 3600 / p.mah * 100;
		p.pol += (p.k * 0.07 * avg - p.pol) * 5 / 60;
		struct charge_in i = in(dk, t / 12 >= busy_from && t / 12 < busy_to);
		i.cycle = cycle((int)low, (int)high);
		i.cycle.in_pulse = pulses;
		if (ma && !pulses)
			i.cycle.rest_min = 0;
		/* Full: the slow cycle ends after 30 s. */
		since_full = c.state == POWERD_CHARGE_FULL ? since_full + 1 : 0;
		if (since_full && since_full < 6)
			i.cycle = cycle(4201, 4201), i.cycle.rest_min = 0;
		charge_tick(&c, &i, now += CHARGE_TICK_MS);
		charge_end_tick(&e, &c, &i.cycle);
		unsigned what = charge_report(&report, &c, 0, true, now);
		r.lines += what != 0;
		if (what & CHARGE_REPORT_SUM)
			charge_report_next(&report, now);
		int seen = charge_end_state(&e, &c);
		r.flips += seen != r.seen;
		r.seen = seen;
		CHECK(c.state != POWERD_CHARGE_FAULT);
		if (c.state == POWERD_CHARGE_ACTIVE && was == POWERD_CHARGE_WAIT)
			r.starts++;
		if (c.state == POWERD_CHARGE_FULL && was != POWERD_CHARGE_FULL && !r.fulls++) {
			r.full_min = t / 12.0;
			r.full_mv = pack_mv(p.soc);
		}
		was = c.state;
	}
	r.rest_mv = pack_mv(p.soc);
	r.soc = p.soc;
	return r;
}

static void run_say(const char *name, const struct run *r) {
	printf("%-34s full after %3.0f min at %4.0f mV, %d starts, H in pulses %d, steady %d, %d "
	       "lines\n",
	        name, r->full_min, r->full_mv, r->starts, r->pulse_high, r->steady_high, r->lines);
}

static void test_steady_packs(void) {
	static const struct {
		const char *name;
		double k;
		int full_mv;
	} packs[] = {{"S75 pack", 1, 4130}, {"EL71 pack", 1.42, 4105}};
	for (unsigned k = 0; k < 2; k++) {
		const struct pack p = {.soc = 13, .k = packs[k].k, .mah = 650, .load = 30};
		char name[48];
		for (int soc = 13; soc < 95; soc += 20) {
			struct pack q = p;
			q.soc = soc;
			struct run r = charge_run(q, 180, ROOM_DK, 0, 0);
			snprintf(name, sizeof(name), "%s from %d %%", packs[k].name, soc);
			run_say(name, &r);
			CHECK_INT(r.fulls, 1);
			CHECK_INT(r.starts, 1);
			CHECK(r.full_mv >= packs[k].full_mv && r.full_mv < 4180);
			CHECK_INT(r.seen, POWERD_CHARGE_FULL);
			CHECK_INT(r.flips, 1);
			CHECK(r.steady_high <= 4285);
			CHECK(r.lines < 40);
		}
		/* A night: a top-up every few hours. */
		struct run r = charge_run(p, 12 * 60, ROOM_DK, 0, 0);
		snprintf(name, sizeof(name), "%s, 12 hours", packs[k].name);
		run_say(name, &r);
		CHECK(r.starts <= 4);
		CHECK_INT(r.flips, 1);
		CHECK(r.rest_mv >= 3990);
		/* A cold and a hot board; a call at the end and one before it. */
		static const struct {
			const char *name;
			int dk, from, to;
		} odd[] = {{"cold board", COLD_DK, 0, 0}, {"hot board", HOT_DK, 0, 0},
		        {"call", ROOM_DK, 40, 60}, {"long call", ROOM_DK, 5, 50}};
		for (unsigned i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
			r = charge_run(p, 180, odd[i].dk, odd[i].from, odd[i].to);
			snprintf(name, sizeof(name), "%s, %s", packs[k].name, odd[i].name);
			run_say(name, &r);
			CHECK_INT(r.starts, 1);
			CHECK(r.full_mv >= 4090);
			CHECK(r.steady_high <= 4285);
		}
		/* The PMIC ignores the programmed current: as without the steady path. */
		static const int from[] = {25, 80};
		for (unsigned i = 0; i < 2; i++) {
			struct pack bad = p;
			bad.ignored = true;
			bad.soc = from[i];
			r = charge_run(bad, 6 * 60, ROOM_DK, 0, 0);
			bad.stock = true;
			struct run stock = charge_run(bad, 6 * 60, ROOM_DK, 0, 0);
			snprintf(name, sizeof(name), "%s from %d %%, ignored", packs[k].name, from[i]);
			run_say(name, &r);
			run_say("  without the steady path", &stock);
			printf("  after 6 h %.1f and %.1f %%\n", r.soc, stock.soc);
			CHECK(r.soc > stock.soc - 1);
			CHECK(r.starts <= stock.starts + 2);
			CHECK(r.pulse_high <= stock.pulse_high + 10);
			CHECK(r.steady_high <= 4350);
			CHECK_INT(r.seen, stock.seen);
		}
	}
}

int main(void) {
	test_report();
	test_check_due();
	test_charger_settle();
	test_radio_low();
	test_peak_limit();
	test_pulsed();
	test_off_ticks();
	test_amc();
	test_health();
	test_high_since_check();
	test_burst_samples();
	test_cycle_duty();
	test_pulse_readings();
	test_duty_95_trace();
	test_pulsed_target();
	test_stepped();
	test_ceiling();
	test_onoff();
	test_channel();
	test_already_full();
	test_temperature();
	test_stale();
	test_unread();
	test_unread_probe();
	test_guard();
	test_timeout();
	test_faults();
	test_unsupported();
	test_codes();
	test_s66_pulsed();
	test_s66_off_ticks();
	test_sgold_never_stepped();
	test_s65_regulator();
	test_sgold_onoff_keep();
	test_s66_onoff();
	test_s66_pause();
	test_sgold_stale();
	test_s66_limits();
	test_steady_owner();
	test_steady_steps();
	test_steady_unlimited();
	test_steady_early();
	test_steady_held();
	test_steady_noise();
	test_steady_hold_off();
	test_steady_guards();
	test_steady_packs();
	return check_result("test_charge");
}
