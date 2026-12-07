/* SPDX-License-Identifier: MIT */
/*
 * powerd's pure parts (services/powerd/src/core.h) on simulated values, per board with the
 * board's battery curve (boards/<board>.toml, doc/hw/battery.md facts 15-19): the gauge, its
 * filter, the alerts over a simulated discharge and charge, the backlight and keypad-lock
 * timers, and the start mode.
 */
#include <stdint.h>
#include <stdio.h>

#include "../lib/check.h"
#include "core.h"

static struct power_battery_profile prof;

static void test_curve(void) {
	const struct power_battery_point *c = prof.curve;

	CHECK_INT(gauge_used(&prof, 2000), 1000);
	CHECK_INT(gauge_used(&prof, c[0].mv), c[0].used);
	CHECK_INT(gauge_used(&prof, c[prof.points - 1].mv), 0);
	CHECK_INT(gauge_used(&prof, 4500), 0);
	CHECK_INT(gauge_capacity(&prof, prof.cutoff_mv), 0);
	CHECK_INT(gauge_capacity(&prof, 3000), 0);
	CHECK_INT(gauge_capacity(&prof, 4200), 100);
	int last_used = 1000, last_cap = 0;
	for (int mv = 3000; mv <= 4300; mv++) {
		int u = gauge_used(&prof, mv), cap = gauge_capacity(&prof, mv);
		CHECK(u <= last_used);
		CHECK(cap >= last_cap && cap <= 100);
		last_used = u;
		last_cap = cap;
	}
	/* Hand-computed from the curves (the same on both boards around here). */
	CHECK_INT(gauge_capacity(&prof, 3700), 13);
	CHECK_INT(gauge_capacity(&prof, 3715), 16);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 3715)), 19);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 4000)), 91);
}

static void test_shown(void) {
	CHECK_INT(gauge_shown(-5), 0);
	CHECK_INT(gauge_shown(0), 0);
	CHECK_INT(gauge_shown(25), 30);
	CHECK_INT(gauge_shown(50), 60);
	CHECK_INT(gauge_shown(65), 75);
	CHECK_INT(gauge_shown(80), 90);
	CHECK_INT(gauge_shown(90), 95);
	CHECK_INT(gauge_shown(100), 100);
	CHECK_INT(gauge_shown(120), 100);
	for (int c = 1; c <= 100; c++)
		CHECK(gauge_shown(c) >= gauge_shown(c - 1));
}

static void test_filter(void) {
	struct gauge g;

	gauge_init(&g, &prof);
	CHECK_INT(gauge_percent(&g), 0);
	CHECK(!gauge_empty(&g));
	gauge_add(&g, 3900, false);
	CHECK_INT(gauge_mv(&g), 3900);
	int p = gauge_percent(&g);
	/* One reading far off (a load peak) doesn't move the median. */
	gauge_add(&g, 3900, false);
	gauge_add(&g, 3300, false);
	CHECK_INT(gauge_mv(&g), 3900);
	CHECK_INT(gauge_percent(&g), p);
	/* A rising voltage without a charger doesn't raise the level (fact 17). */
	for (int i = 0; i < 10; i++)
		gauge_add(&g, 4050, false);
	CHECK(gauge_mv(&g) > 4000);
	CHECK_INT(gauge_percent(&g), p);
	/* A falling one lowers it, smoothed. */
	gauge_add(&g, 3700, false);
	CHECK(gauge_mv(&g) > 3700);
	for (int i = 0; i < 30; i++)
		gauge_add(&g, 3700, false);
	CHECK_INT(gauge_mv(&g), 3700);
	CHECK_INT(gauge_percent(&g), 15);
	/* Plugging in restarts the filter at the new voltage, and the level follows it up. */
	gauge_add(&g, 4000, true);
	CHECK_INT(gauge_mv(&g), 4000);
	CHECK_INT(gauge_percent(&g), 91);
	/* Unplugging restarts it again. */
	gauge_add(&g, 3800, false);
	CHECK_INT(gauge_mv(&g), 3800);
	/* Down to the cut-off. */
	gauge_reset(&g);
	gauge_add(&g, prof.cutoff_mv, false);
	CHECK(gauge_empty(&g));
	CHECK_INT(gauge_percent(&g), 0);
	/* Out-of-range readings are clamped, not wrapped. */
	gauge_reset(&g);
	gauge_add(&g, -5, false);
	CHECK_INT(gauge_mv(&g), 0);
	gauge_reset(&g);
	gauge_add(&g, 70000, false);
	CHECK_INT(gauge_mv(&g), 0xFFFF);
}

static const struct policy_cfg cfg = {.brightness = 5, .backlight_ms = 30000, .autolock_ms = 60000};

/* A discharge from full with noise, a reading every 2 s: one low alert, repeated every
   POLICY_LOW_REPEAT_MS, then one empty alert, then the switch-off 15 s later. The level never
   rises. */
static void test_discharge(void) {
	struct gauge g;
	struct policy p;
	uint32_t now = 1000, seed = 1;
	int low = 0, repeats = 0, empty = 0, shutdown = 0, last = 100, low_pct = -1, empty_pct = -1;
	uint32_t empty_at = 0, off_at = 0, low_at = 0, first_low = 0;

	gauge_init(&g, &prof);
	policy_init(&p, &cfg, now);
	for (int mv10 = 41500; mv10 > 33000 && !shutdown; mv10 -= 7) {
		seed = seed * 1103515245u + 12345u;
		int noise = (int)((seed >> 16) % 41) - 20;
		if ((seed >> 8) % 50 == 0)
			noise -= 250; /* a load peak */
		gauge_add(&g, mv10 / 10 + noise, false);
		int pct = gauge_percent(&g);
		CHECK(pct <= last);
		last = pct;
		uint32_t act = policy_battery(&p, pct, gauge_empty(&g), false, now);
		if (act & POLICY_ACT_ALERT_LOW) {
			low++;
			low_pct = pct;
			low_at = first_low = now;
		}
		if (act & POLICY_ACT_ALERT_EMPTY) {
			empty++;
			empty_pct = pct;
			empty_at = now;
		}
		for (uint32_t t = 0; t < 2000 && !shutdown; t += 100) {
			now += 100;
			uint32_t tick = policy_tick(&p, now);
			if (tick & POLICY_ACT_ALERT_LOW) {
				CHECK(low == 1 && !empty);
				CHECK_INT(now - low_at, POLICY_LOW_REPEAT_MS);
				repeats++;
				low_at = now;
			}
			if (tick & POLICY_ACT_SHUTDOWN) {
				shutdown++;
				off_at = now;
			}
		}
	}
	printf("discharge: low at %d %% and %d times again in %u s, empty at %d %%, off %u ms after\n",
	        low_pct, repeats, (unsigned)((empty_at - first_low) / 1000), empty_pct,
	        (unsigned)(off_at - empty_at));
	CHECK_INT(low, 1);
	CHECK_INT(repeats, (int)((empty_at - first_low) / POLICY_LOW_REPEAT_MS));
	CHECK(low_pct <= POLICY_LOW_PERCENT && low_pct > POLICY_EMPTY_PERCENT);
	CHECK_INT(empty, 1);
	CHECK(empty_pct <= POLICY_EMPTY_PERCENT);
	CHECK_INT(shutdown, 1);
	CHECK(off_at - empty_at >= POLICY_EMPTY_GRACE_MS &&
	        off_at - empty_at < POLICY_EMPTY_GRACE_MS + 200);
	CHECK_INT(policy_tick(&p, now + 100000), 0);
}

static void test_alerts(void) {
	struct policy p;
	uint32_t now = 0;

	policy_init(&p, &cfg, now);
	CHECK_INT(policy_battery(&p, 50, false, false, now), 0);
	CHECK_INT(policy_battery(&p, 10, false, false, now), POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	CHECK_INT(p.alert, POWERD_ALERT_LOW);
	CHECK_INT(policy_battery(&p, 9, false, false, now), 0);
	/* The charger clears the level; unplugged again at 9 % the dialog is not shown again. */
	CHECK_INT(policy_battery(&p, 9, false, true, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 9, false, false, now), POLICY_ACT_LEVEL);
	/* Above 10 % it re-arms. */
	CHECK_INT(policy_battery(&p, 11, false, false, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 10, false, false, now), POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	/* The cut-off voltage is empty whatever the level. */
	CHECK_INT(policy_battery(&p, 8, true, false, now), POLICY_ACT_ALERT_EMPTY | POLICY_ACT_LEVEL);
	CHECK(p.empty_due);
	/* A charger cancels the switch-off. */
	now += 5000;
	CHECK_INT(policy_battery(&p, 3, false, true, now), POLICY_ACT_LEVEL);
	CHECK(!p.empty_due);
	CHECK_INT(policy_tick(&p, now + 60000) & POLICY_ACT_SHUTDOWN, 0);
	/* Empty straight from full (a fake reading) skips the low dialog. */
	policy_init(&p, &cfg, now);
	CHECK_INT(policy_battery(&p, 2, false, false, now), POLICY_ACT_ALERT_EMPTY | POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 5, false, false, now), POLICY_ACT_LEVEL);
	CHECK(!p.empty_due);
	CHECK_INT(policy_wait_ms(&p, now) < UINT32_MAX, 1);
}

/* "Battery low" again every POLICY_LOW_REPEAT_MS while the level stays low without a charger;
   also while the backlight timers are inhibited. */
static void test_low_repeat(uint32_t t0) {
	struct policy p;
	uint32_t now = t0;

	policy_init(&p, &cfg, now);
	policy_inhibit(&p, true, now);
	CHECK_INT(policy_battery(&p, 9, false, false, now), POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	CHECK_INT(policy_wait_ms(&p, now), POLICY_LOW_REPEAT_MS);
	CHECK_INT(policy_tick(&p, now + POLICY_LOW_REPEAT_MS - 1) & POLICY_ACT_ALERT_LOW, 0);
	now += POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_tick(&p, now) & POLICY_ACT_ALERT_LOW, POLICY_ACT_ALERT_LOW);
	CHECK_INT(policy_tick(&p, now + 1) & POLICY_ACT_ALERT_LOW, 0);
	CHECK_INT(policy_wait_ms(&p, now), POLICY_LOW_REPEAT_MS);
	/* A charger stops the repeats; unplugged at a low level they start again a full interval
	   later, without an alert at once (the level hasn't been above 10 %). */
	now += 1000;
	CHECK_INT(policy_battery(&p, 9, false, true, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_tick(&p, now + 10 * POLICY_LOW_REPEAT_MS) & POLICY_ACT_ALERT_LOW, 0);
	now += 10 * POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_battery(&p, 8, false, false, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_tick(&p, now + POLICY_LOW_REPEAT_MS - 1) & POLICY_ACT_ALERT_LOW, 0);
	CHECK_INT(policy_tick(&p, now + POLICY_LOW_REPEAT_MS) & POLICY_ACT_ALERT_LOW,
	        POLICY_ACT_ALERT_LOW);
	/* Once empty, no more "Battery low". */
	now += POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_battery(&p, 3, false, false, now) & POLICY_ACT_ALERT_EMPTY,
	        POLICY_ACT_ALERT_EMPTY);
	CHECK_INT(policy_tick(&p, now + 2 * POLICY_LOW_REPEAT_MS) & POLICY_ACT_ALERT_LOW, 0);
}

static void test_timers(uint32_t t0) {
	struct policy p;
	uint32_t now = t0;

	policy_init(&p, &cfg, now);
	CHECK_INT(p.screen, POWERD_SCREEN_OFF);
	CHECK_INT(policy_level(&p), 0);
	CHECK_INT(policy_activity(&p, now), POLICY_ACT_SCREEN);
	CHECK_INT(policy_level(&p), 5);
	CHECK_INT(policy_wait_ms(&p, now), 30000);
	CHECK_INT(policy_tick(&p, now + 29999), 0);
	CHECK_INT(policy_tick(&p, now + 30000), POLICY_ACT_SCREEN);
	CHECK_INT(p.screen, POWERD_SCREEN_DIM);
	CHECK_INT(policy_level(&p), POLICY_DIM_LEVEL);
	CHECK_INT(policy_wait_ms(&p, now + 30000), POLICY_DIM_MS);
	CHECK_INT(policy_tick(&p, now + 35000), POLICY_ACT_SCREEN);
	CHECK_INT(p.screen, POWERD_SCREEN_OFF);
	CHECK_INT(policy_level(&p), 0);
	CHECK_INT(policy_wait_ms(&p, now + 35000), 25000);
	CHECK_INT(policy_tick(&p, now + 60000), POLICY_ACT_AUTOLOCK);
	CHECK_INT(policy_tick(&p, now + 90000), 0);
	CHECK_INT(policy_wait_ms(&p, now + 90000), UINT32_MAX);

	/* A key restarts everything. */
	now += 100000;
	CHECK_INT(policy_activity(&p, now), POLICY_ACT_SCREEN);
	CHECK_INT(policy_activity(&p, now + 10), 0);
	CHECK_INT(policy_tick(&p, now + 20000), 0);
	CHECK_INT(policy_activity(&p, now + 20000), 0);
	CHECK_INT(policy_tick(&p, now + 49999), 0);
	CHECK_INT(policy_tick(&p, now + 50000), POLICY_ACT_SCREEN);

	/* Inhibit: nothing times out; ending it lights the screen and restarts the timers. */
	now += 200000;
	policy_activity(&p, now);
	CHECK_INT(policy_inhibit(&p, true, now), 0);
	CHECK_INT(policy_tick(&p, now + 1000000), 0);
	CHECK_INT(policy_wait_ms(&p, now), UINT32_MAX);
	CHECK_INT(policy_inhibit(&p, false, now + 1000000), POLICY_ACT_SCREEN);
	CHECK_INT(policy_tick(&p, now + 1000000 + 29999), 0);

	/* New settings: never lock, 10 s backlight, brightness 2 (dimmed stays at 1). */
	now += 2000000;
	struct policy_cfg c2 = {.brightness = 2, .backlight_ms = 10000, .autolock_ms = 0};
	CHECK_INT(policy_configure(&p, &c2, now), POLICY_ACT_SCREEN);
	CHECK_INT(policy_level(&p), 2);
	CHECK_INT(policy_tick(&p, now + 10000), POLICY_ACT_SCREEN);
	CHECK_INT(policy_level(&p), 1);
	CHECK_INT(policy_tick(&p, now + 15000), POLICY_ACT_SCREEN);
	CHECK_INT(policy_tick(&p, now + 1000000), 0);

	/* Charge-only mode: the backlight times out, the keypad never locks. */
	policy_init(&p, &cfg, now);
	p.charge_mode = true;
	policy_activity(&p, now);
	CHECK_INT(policy_tick(&p, now + 30000), POLICY_ACT_SCREEN);
	CHECK_INT(policy_tick(&p, now + 35000), POLICY_ACT_SCREEN);
	CHECK_INT(policy_tick(&p, now + 100000), 0);
}

static void test_start(void) {
	int min = prof.start_min_mv;

	CHECK_INT(policy_start_mode(POWER_START_KEY, false, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_ALARM, false, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, true, 3800, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, true, 3000, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_KEY, true, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, min, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_KEY, true, min, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, min + 1, min), POWERD_MODE_NORMAL);
	/* A broken measurement doesn't switch the phone off. */
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, 0, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, POLICY_PLAUSIBLE_MV - 1, min),
	        POWERD_MODE_NORMAL);
	CHECK_STR(policy_screen_name(POWERD_SCREEN_DIM), "dim");
	CHECK_STR(policy_alert_name(POWERD_ALERT_EMPTY), "empty");
	CHECK_STR(policy_alert_name(7), "?");
}

int main(void) {
	power_battery_profile(&prof);
	CHECK(prof.points >= 2);
	CHECK(prof.cutoff_mv > 3000 && prof.cutoff_mv < 3600);
	test_curve();
	test_shown();
	test_filter();
	test_discharge();
	test_alerts();
	test_timers(1000);
	test_timers(UINT32_MAX - 40000); /* the millisecond clock wraps */
	test_low_repeat(1000);
	test_low_repeat(UINT32_MAX - POLICY_LOW_REPEAT_MS / 2);
	test_start();
	return check_result("test_powerd");
}
