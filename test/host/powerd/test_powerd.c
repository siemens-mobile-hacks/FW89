/* SPDX-License-Identifier: MIT */
/*
 * powerd's pure parts (services/powerd/src/core.h) on simulated values, per board with the
 * board's battery curve (boards/<board>.toml, doc/hw/battery.md facts 15-19): the gauge, its
 * filter, the alerts over a simulated discharge and charge, the backlight and keypad-lock
 * timers, the backlight's retries after a failed write, and the start mode.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>

#include "../lib/check.h"
#include "board.h"
#include "core.h"
#include "sgold_gauge.h"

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
	/* Hand-computed from the curves (the same on the EL71 and S75 around here). */
#if FW89_IMAGE_HAS_S68
	CHECK_INT(gauge_capacity(&prof, 3700), 11);
	CHECK_INT(gauge_capacity(&prof, 3715), 14);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 3715)), 16);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 4000)), 92);
#else
	CHECK_INT(gauge_capacity(&prof, 3700), 13);
	CHECK_INT(gauge_capacity(&prof, 3715), 16);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 3715)), 19);
	CHECK_INT(gauge_shown(gauge_capacity(&prof, 4000)), 91);
#endif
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

/* The most the stock's average (fact 38) falls in a 5 s tick once its ring holds only falling
   entries (2 mV at the first tick, then up to 4). */
#define STOCK_FALL_MV 4u

/* Readings every 2 s; the gauge's average moves on the stock's 5 s tick. */
static uint32_t clock_ms;

static void add(struct gauge *g, int mv, bool charging, bool loaded) {
	clock_ms += 2000;
	gauge_add(g, mv, charging ? GAUGE_SUPPLIED : GAUGE_BATTERY, loaded, clock_ms);
}

/* Readings at mv for ms, the first included. */
static void hold(struct gauge *g, int mv, bool charging, bool loaded, uint32_t ms) {
	for (uint32_t t = 0; t <= ms; t += 2000)
		add(g, mv, charging, loaded);
}

static void test_filter(void) {
	struct gauge g;

	gauge_init(&g, &prof);
	CHECK_INT(gauge_percent(&g), 0);
	CHECK(!gauge_empty(&g));
	add(&g, 3900, false, false);
	CHECK_INT(gauge_mv(&g), 3900);
	int p = gauge_percent(&g);
	/* One reading far off (a load peak) doesn't move the median. */
	add(&g, 3900, false, false);
	add(&g, 3300, false, false);
	CHECK_INT(gauge_mv(&g), 3900);
	CHECK_INT(gauge_percent(&g), p);
	/* A rising voltage without a charger doesn't raise the level (fact 17). */
	hold(&g, 3950, false, false, 10 * 60 * 1000);
	CHECK_INT(gauge_mv(&g), 3950);
	CHECK_INT(gauge_percent(&g), p);
	/* A falling one lowers it through the stock's average (fact 38): at most STOCK_FALL_MV a 5 s
	   tick, and the capacity only at a measurement. The fall of 250 mV is a step, held for
	   GAUGE_LEARN_MS as a load that started; without load it is then the rested voltage. */
	add(&g, 3700, false, false);
	CHECK_INT(gauge_mv(&g), 3950);
	int cap = g.capacity, mv = gauge_mv(&g);
	hold(&g, 3700, false, false, GAUGE_LEARN_MS - 4000);
	CHECK_INT(gauge_mv(&g), mv);
	CHECK_INT(g.capacity, cap);
	hold(&g, 3700, false, false, 60000);
	CHECK(gauge_mv(&g) < mv && mv - gauge_mv(&g) <= (int)(STOCK_FALL_MV * 60000 / GAUGE_TICK_MS));
	for (int i = 0; i < 30 * 60; i++)
		add(&g, 3700, false, false);
	CHECK_INT(gauge_mv(&g), 3700);
	CHECK_INT(gauge_percent(&g), gauge_shown(gauge_capacity(&prof, 3700)));
	/* Plugging in restarts the filter at the new voltage but keeps the level: with a charger the
	   voltage never raises it (battery.md facts 41-43). */
	int held = g.capacity;
	add(&g, 4000, true, false);
	CHECK_INT(gauge_mv(&g), 4000);
	CHECK_INT(g.capacity, held);
	CHECK_INT(g.plugin, held);
	/* Unplugging restarts it again, the level kept (fact 44). */
	add(&g, 3800, false, false);
	CHECK_INT(gauge_mv(&g), 3800);
	CHECK_INT(g.capacity, held);
	/* At the cut-off without load for GAUGE_EMPTY_HOLD_MS: empty, level 0 (facts 19-20). */
	gauge_reset(&g);
	hold(&g, prof.cutoff_mv, false, false, GAUGE_EMPTY_HOLD_MS - 2000);
	CHECK(!gauge_empty(&g));
	add(&g, prof.cutoff_mv, false, false);
	CHECK(gauge_empty(&g));
	CHECK_INT(gauge_percent(&g), 0);
	/* Kept while the reading recovers (fact 20); a charger or a restart clears it. */
	for (int i = 0; i < 10; i++)
		add(&g, prof.cutoff_mv + 100, false, false);
	CHECK(gauge_empty(&g));
	add(&g, prof.cutoff_mv, true, false);
	CHECK(!gauge_empty(&g));
	hold(&g, prof.cutoff_mv, false, false, GAUGE_EMPTY_HOLD_MS);
	CHECK(gauge_empty(&g));
	gauge_reset(&g);
	hold(&g, prof.cutoff_mv + 1, false, false, 10 * 60 * 1000);
	CHECK(!gauge_empty(&g));
	/* At the floor, at any load, for GAUGE_FLOOR_HOLD_MS, even while the estimate and the level
	   are well above empty. */
	gauge_reset(&g);
	hold(&g, 3900, false, false, 60 * 1000);
	hold(&g, prof.cutoff_floor_mv + 1, false, true, 2 * 60 * 1000);
	CHECK(!gauge_empty(&g));
	CHECK(gauge_percent(&g) > 30);
	hold(&g, prof.cutoff_floor_mv, false, true, GAUGE_FLOOR_HOLD_MS + 4000);
	CHECK(gauge_empty(&g));
	/* Out-of-range readings are clamped, not wrapped. */
	gauge_reset(&g);
	add(&g, -5, false, false);
	CHECK_INT(gauge_mv(&g), 0);
	gauge_reset(&g);
	add(&g, 70000, false, false);
	CHECK_INT(gauge_mv(&g), 0xFFFF);
}

/*
 * The owner's EL71 (FW89 e87b5ca, RAM boot, radio receive-only, screen on at level 1; a battery
 * that may be old): the readings fell from 3861 to 3704 mV in 150 s and the old gauge from 69 to
 * 16 %. The raw readings of that log at their times, linear in between; the first before the
 * screen lit.
 */
static const struct {
	int s;
	int mv;
} owner_el71[] = {{0, 3861}, {18, 3777}, {36, 3757}, {55, 3763}, {75, 3768}, {95, 3739},
        {112, 3704}, {130, 3707}, {150, 3704}};

static int owner_mv(int ms) {
	const unsigned int n = sizeof(owner_el71) / sizeof(owner_el71[0]);

	for (unsigned int i = 1; i < n; i++)
		if (ms <= owner_el71[i].s * 1000) {
			int t0 = owner_el71[i - 1].s * 1000, t1 = owner_el71[i].s * 1000;
			return owner_el71[i - 1].mv +
			       (owner_el71[i].mv - owner_el71[i - 1].mv) * (ms - t0) / (t1 - t0);
		}
	return owner_el71[n - 1].mv;
}

static void test_owner_log(void) {
	struct gauge g;
	int ms = 0;

	gauge_init(&g, &prof);
	add(&g, owner_mv(0), false, false);
	int start = gauge_percent(&g), last = start;
	/* The log's 150 s, then 20 minutes more at its last reading, the screen on throughout: the
	   load doesn't change, so the offset stays learned and the level holds. */
	while (ms < (150 + 20 * 60) * 1000) {
		ms += 2000;
		add(&g, owner_mv(ms), false, true);
		int pct = gauge_percent(&g);
		CHECK(pct <= last);
		last = pct;
		if (ms == 150 * 1000) {
			printf("owner's EL71 after 150 s: %d %% (log: 69 to 16 %%), offset %d mV, mv %d\n", pct,
			        g.offset[1], gauge_mv(&g));
			CHECK(start - pct <= 3);
		}
	}
	printf("owner's EL71: %d %% at the start, %d %% after 22.5 min\n", start, last);
	CHECK(start >= 60);
	CHECK(start - last <= 3);
	/* Then the screen goes off and the battery recovers to 3830 mV: held while it relaxes, then
	   that is the rested voltage (31 mV of the learned drop was discharge, 2026-12-19), the
	   offset under load is corrected, and the level follows it and a later fall. */
	int cap = g.capacity, mv = gauge_mv(&g), sag = g.offset[1];
	for (int i = 0; i < 40; i++)
		add(&g, 3790 + i, false, false);
	CHECK_INT(g.capacity, cap);
	for (int i = 0; i < 60; i++)
		add(&g, 3830, false, false);
	CHECK_INT(g.offset[0], 0);
	CHECK_INT(g.offset[1], sag - (mv - 3830));
	hold(&g, 3830, false, false, 5 * 60 * 1000);
	CHECK_INT(gauge_mv(&g), 3830);
	CHECK_INT(g.capacity, gauge_capacity(&prof, 3830));
	for (int i = 0; i < 30 * 30; i++) {
		int c = g.capacity;
		add(&g, 3830 - 60 * i / (30 * 30), false, false);
		CHECK(c >= g.capacity && c - g.capacity <= 2);
	}
	CHECK(gauge_mv(&g) <= mv - 85);
	CHECK(g.capacity - gauge_capacity(&prof, gauge_mv(&g)) <= 2); /* a minute's measurement lag */
}

/* A key every minute (36 s lit with a 60 mV sag, 24 s dark) for an hour while the rested voltage
   falls 1 mV a minute: the short loads reuse the learned offset, and the level follows the
   discharge. */
static void test_toggles(void) {
	struct gauge g;
	int rest = 3950;

	gauge_init(&g, &prof);
	for (int i = 0; i < 150; i++)
		add(&g, rest, false, false);
	for (int i = 0; i < 150; i++)
		add(&g, rest - 60, false, true);
	for (int i = 0; i < 150; i++)
		add(&g, rest, false, false);
	int cap = g.capacity;
	for (int min = 0; min < 60; min++, rest--) {
		for (int i = 0; i < 18; i++)
			add(&g, rest - 60, false, true);
		for (int i = 0; i < 12; i++)
			add(&g, rest, false, false);
	}
	printf("toggles: capacity %d -> %d, %d at the rested voltage\n", cap, g.capacity,
	        gauge_capacity(&prof, rest));
	CHECK(g.capacity < cap);
	CHECK(g.capacity - gauge_capacity(&prof, rest) <= 3 &&
	        g.capacity >= gauge_capacity(&prof, rest));
}

/* An unexplained drop of 300 mV that lasts. Under load it is a load that started: the level holds.
   Without load it is held while the battery would relax, then it is the rested voltage, reached
   through the stock's average (at most STOCK_FALL_MV a tick, fact 38), the capacity lowered once a
   minute. */
static void test_fall_rate(void) {
	struct gauge g;

	gauge_init(&g, &prof);
	hold(&g, 3950, false, true, 10 * 60 * 1000);
	int cap = g.capacity;
	hold(&g, 3650, false, true, 30 * 60 * 1000);
	CHECK_INT(g.capacity, cap);
	CHECK_INT(g.offset[1], 300);

	gauge_init(&g, &prof);
	hold(&g, 3950, false, false, 10 * 60 * 1000);
	int mv = gauge_mv(&g);
	uint32_t from = clock_ms;
	int last = cap;
	while (clock_ms - from < 30 * 60 * 1000) {
		add(&g, 3650, false, false);
		CHECK(mv - gauge_mv(&g) <=
		        (int)(STOCK_FALL_MV * (clock_ms - from) / GAUGE_TICK_MS + STOCK_FALL_MV));
		CHECK(g.capacity <= last);
		if (clock_ms - from <= GAUGE_LEARN_MS)
			CHECK_INT(g.capacity, cap);
		last = g.capacity;
	}
	CHECK_INT(gauge_mv(&g), 3650);
	CHECK_INT(g.capacity, gauge_capacity(&prof, 3650));

	/* A step of the rested voltage leaves the offset under load as it was. */
	gauge_init(&g, &prof);
	hold(&g, 3950, false, false, 10 * 60 * 1000);
	hold(&g, 3890, false, true, 5 * 60 * 1000);
	hold(&g, 3950, false, false, 5 * 60 * 1000);
	CHECK_INT(g.offset[1], 60);
	hold(&g, 3900, false, false, 5 * 60 * 1000);
	CHECK_INT(g.offset[0], 0);
	CHECK_INT(g.offset[1], 60);
	CHECK_INT(gauge_mv(&g), 3900);
}

/* Readings along a piecewise-linear path of {s, mv, loaded} points, with +-15 mV of noise; the
   level never rises and changes only at a measurement; returns the lowest median. */
struct leg {
	int s, mv;
	bool loaded;
};

static int replay(struct gauge *g, const struct leg *legs, unsigned int n, uint32_t *seed) {
	int lowest = 0xFFFF, last = 100, cap = g->capacity;

	for (int ms = 0; ms <= legs[n - 1].s * 1000; ms += 2000) {
		unsigned int i = 1;
		while (i < n - 1 && ms > legs[i].s * 1000)
			i++;
		const struct leg *a = &legs[i - 1], *b = &legs[i];
		int mv = ms <= a->s * 1000
		                 ? a->mv
		                 : a->mv + (b->mv - a->mv) * (ms - a->s * 1000) / ((b->s - a->s) * 1000);
		*seed = *seed * 1103515245u + 12345u;
		mv += (int)((*seed >> 16) % 31) - 15;
		add(g, mv, false, ms <= a->s * 1000 ? a->loaded : b->loaded);
		if (g->median < lowest)
			lowest = g->median;
		int pct = gauge_percent(g);
		CHECK(pct <= last);
		last = pct;
		CHECK(gauge_empty(g) || g->capacity == cap || g->measure_ms == 0);
		cap = g->capacity;
	}
	return lowest;
}

/*
 * The owner's EL71 on 2026-12-12 (FW89 f9b8b383, RAM boot, about 70 % by the stock, no charger;
 * screen on, playback tries, the receiver scanning, 208 MHz without sleep). powerd's lines: rested
 * 3887 mV, then under load raw 3577, 3478, 3437, 3388, 3368 mV over about 40 minutes with the
 * offset learned at the start, 151 mV; the old rule took the median reading under load against
 * the loaded cut-off (EL71 3400 mV) and switched off at 70 %, the estimate at 3668 mV. The times
 * between the lines are not in the log: the path spreads them over the 40 minutes, the last step a
 * playback starting, and holds the last reading 20 minutes more. No switch-off.
 */
static void test_owner_2026_12_12(void) {
	static const struct leg evening[] = {{0, 3887, false}, {20, 3736, true}, {120, 3736, true},
	        {600, 3577, true}, {1200, 3478, true}, {1800, 3437, true}, {2280, 3388, true},
	        {2400, 3368, true}, {3600, 3368, true}};
	/* The earlier session: rested 3934, then 3707 (offset 125), 3580, a pause, 3600 (235), 3649
	   (261). */
	static const struct leg earlier[] = {{0, 3934, false}, {20, 3809, true}, {180, 3809, true},
	        {480, 3707, true}, {780, 3580, true}, {800, 3700, false}, {980, 3700, false},
	        {1000, 3600, true}, {1300, 3600, true}, {1600, 3649, true}};
	struct gauge g;
	uint32_t seed = 7;

	gauge_init(&g, &prof);
	int lowest = replay(&g, evening, sizeof(evening) / sizeof(evening[0]), &seed);
	printf("owner 2026-12-12: lowest median %d mV under load, offset %d mV, estimate %d mV, "
	       "%d %% after an hour, empty %d\n",
	        lowest, g.offset[1], gauge_mv(&g), gauge_percent(&g), gauge_empty(&g));
	CHECK(lowest <= 3400); /* the old rule's switch-off */
	CHECK(!gauge_empty(&g));
	CHECK(gauge_percent(&g) > 0);

	gauge_init(&g, &prof);
	replay(&g, earlier, sizeof(earlier) / sizeof(earlier[0]), &seed);
	CHECK(!gauge_empty(&g));
}

/*
 * The owner's EL71 on 2026-12-19 (FW89 7bcc2e0d debug, no charger). Logged: rested 3794 mV at the
 * start (51 %), 3797 mV with the screen lit at 5.7 s (52 %), then with the camera running 3713,
 * 3707, 3728 mV at 10-20 s, three 1280x1024 pictures at 42-62 s, the camera closed at 66 s,
 * organizer apps, music and keys, the screen off from 335 to 448 s, a switch-off at 498 s; no
 * other battery line, so 52 % throughout. The next start read 3736 mV rested (24 %) and 3739-3742
 * with the screen lit, so the screen's sag is under 20 mV. Here: the rested voltage falls linearly
 * to 3740 mV, the screen's sag is 15 mV, the camera's 85 (110 while taking a picture), the
 * battery recovers over 30 s after the screen goes off, readings every 5 s as powerd takes them,
 * +-5 mV of noise. The level must fall during the session, never rise, and end within 10 points
 * of what the next start shows.
 */
static int owner_1219_mv(int ms, bool dark, bool *loaded) {
	int rest = 3794 - 54 * ms / 498000;
	*loaded = ms >= 5000 && (!dark || ms < 335000 || ms >= 448000);
	if (!*loaded)
		return ms < 5000 ? rest : rest - (ms < 365000 ? 15 * (365000 - ms) / 30000 : 0);
	if ((ms >= 37000 && ms < 43000) || (ms >= 52000 && ms < 55000) || (ms >= 60000 && ms < 63000))
		return rest - 110;
	if (ms >= 8000 && ms < 66000)
		return rest - 85;
	return rest - 15;
}

/* The session as logged (dark: the screen off at 335-448 s) or lit throughout. */
static void owner_1219(bool dark) {
	struct gauge g;
	uint32_t seed = 19;
	bool loaded = false;

	gauge_init(&g, &prof);
	gauge_add(&g, owner_1219_mv(0, dark, &loaded), GAUGE_BATTERY, loaded, 740);
	int start = gauge_percent(&g), last = start, changes = 0;
	for (int ms = 5000; ms <= 498000; ms += 5000) {
		seed = seed * 1103515245u + 12345u;
		int mv = owner_1219_mv(ms, dark, &loaded) + (int)((seed >> 16) % 11) - 5;
		gauge_add(&g, mv, GAUGE_BATTERY, loaded, 740 + (uint32_t)ms);
		int pct = gauge_percent(&g);
		CHECK(pct <= last);
		changes += pct != last;
		last = pct;
	}
	int next = gauge_shown(gauge_capacity(&prof, 3736));
	printf("owner 2026-12-19%s: %d %% at the start, %d %% at the switch-off (%d changes), the "
	       "next start %d %%; offsets %d/%d mV, estimate %d mV\n",
	        dark ? "" : " lit", start, last, changes, next, g.offset[0], g.offset[1], gauge_mv(&g));
	CHECK(last < start);
	CHECK(last - next <= 10 && next - last <= 10);
}

static void test_owner_2026_12_19(void) {
	owner_1219(true);
	owner_1219(false);
}

/* A rested battery that really runs down below the cut-off switches off, GAUGE_EMPTY_HOLD_MS after
   its median reached it and from a level already near 0; a dip of 20 s doesn't. */
static void test_empty_at_rest(void) {
	static const struct leg down[] = {{0, 3700, false}, {1200, 3440, false}, {1500, 3440, false}};
	struct gauge g;
	uint32_t seed = 3, since = 0;
	int before = -1;
	bool below = false;

	gauge_init(&g, &prof);
	hold(&g, 3700, false, false, 60 * 1000);
	for (int ms = 0; ms <= down[2].s * 1000 && !gauge_empty(&g); ms += 2000) {
		int mv = ms >= 1200 * 1000 ? 3440 : 3700 - 260 * ms / (1200 * 1000);
		seed = seed * 1103515245u + 12345u;
		before = gauge_percent(&g);
		add(&g, mv + (int)((seed >> 16) % 31) - 15, false, false);
		if (g.median <= prof.cutoff_mv && !below)
			since = clock_ms;
		below = g.median <= prof.cutoff_mv;
	}
	printf("empty at rest: %d %% before, the median at the cut-off for %u ms\n", before,
	        (unsigned)(clock_ms - since));
	CHECK(gauge_empty(&g));
	CHECK(below && clock_ms - since == GAUGE_EMPTY_HOLD_MS);
	CHECK(before <= 5);

	gauge_init(&g, &prof);
	hold(&g, 3560, false, false, 5 * 60 * 1000);
	hold(&g, prof.cutoff_mv - 100, false, false, 18 * 1000);
	hold(&g, 3560, false, false, 5 * 60 * 1000);
	CHECK(!gauge_empty(&g));
}

/* A second voltage dip must earn the full hold again, even across a clock wrap. */
static void test_floor_hold(void) {
	struct gauge g;
	const int floor = prof.cutoff_floor_mv;
	uint32_t t = UINT32_MAX - GAUGE_FLOOR_HOLD_MS / 2;

	gauge_init(&g, &prof);
	gauge_add(&g, floor, GAUGE_BATTERY, true, t - 10000);
	gauge_add(&g, floor + 1, GAUGE_BATTERY, true, t - 8000);
	gauge_add(&g, floor + 1, GAUGE_BATTERY, true, t - 6000);
	CHECK(g.median > floor);
	gauge_add(&g, floor, GAUGE_BATTERY, true, t - 2000);
	gauge_add(&g, floor, GAUGE_BATTERY, true, t);
	CHECK_INT(g.median, floor);
	gauge_add(&g, floor, GAUGE_BATTERY, true, t + GAUGE_FLOOR_HOLD_MS - 1);
	CHECK(!gauge_empty(&g));
	gauge_add(&g, floor, GAUGE_BATTERY, true, t + GAUGE_FLOOR_HOLD_MS);
	CHECK(gauge_empty(&g));

	/* The charger cancels a pending floor condition, even at a sustained low voltage. */
	gauge_reset(&g);
	hold(&g, floor, false, true, GAUGE_FLOOR_HOLD_MS - 2000);
	hold(&g, floor, true, true, GAUGE_EMPTY_HOLD_MS);
	CHECK(!gauge_empty(&g));
	hold(&g, floor, false, true, GAUGE_FLOOR_HOLD_MS - 2000);
	CHECK(!gauge_empty(&g));
	add(&g, floor, false, true);
	CHECK(gauge_empty(&g));
}

/* Under a steady load whose sag was learned, a rested estimate that falls below the cut-off while
   the readings stay above the floor: the level comes down with the estimate, never below its
   level, and the battery is empty only once it is 0. */
static void test_empty_estimate(void) {
	struct gauge g;
	int last = 100, before = -1;

	/* A sag of 200 mV; the readings end 20 mV below the cut-off less the sag, above the floor. */
	const int end = prof.cutoff_mv - 220;
	CHECK(end > prof.cutoff_floor_mv + 30);
	gauge_init(&g, &prof);
	add(&g, 3800, false, false);
	hold(&g, 3600, false, true, 3 * 60 * 1000);
	CHECK(g.offset[1] >= 190);
	for (int i = 0; i < 2 * 3600 / 2 && !gauge_empty(&g); i++) {
		int mv = i < 3600 / 2 ? 3600 - (3600 - end) * i / (3600 / 2) : end;
		before = gauge_percent(&g);
		add(&g, mv, false, true);
		CHECK(gauge_empty(&g) || g.capacity >= gauge_capacity(&prof, gauge_mv(&g)));
		last = gauge_percent(&g);
	}
	printf("empty from the estimate: estimate %d mV, %d %% before\n", gauge_mv(&g), before);
	CHECK(gauge_empty(&g));
	CHECK_INT(before, 0);
	CHECK_INT(last, 0);
}

static const struct policy_cfg cfg = {.brightness = 5, .backlight_ms = 30000, .autolock_ms = 60000};

/* The voltage at a used capacity (per mille * 1000) on the board's curve; past empty it falls on
   by 1 mV per 10 per mille. */
static int curve_mv(int used_k) {
	const struct power_battery_point *c = prof.curve;

	if (used_k >= c[0].used * 1000)
		return c[0].mv - (used_k - c[0].used * 1000) / 10000;
	for (unsigned int i = prof.points - 1; i > 0; i--)
		if (used_k <= c[i - 1].used * 1000)
			return c[i].mv - (int)((int64_t)(c[i].mv - c[i - 1].mv) * (used_k - c[i].used * 1000) /
			                         ((c[i - 1].used - c[i].used) * 1000));
	return c[0].mv;
}

/* A discharge from full, even in charge over 4 hours, with noise, a reading every 2 s: one low
   alert, repeated once after POLICY_LOW_REPEAT_MS, then an empty alert GAUGE_EMPTY_HOLD_MS after the
   median reached the cut-off, then the switch-off 15 s later. The level never rises. */
static void test_discharge(void) {
	struct gauge g;
	struct policy p;
	uint32_t now = 1000, seed = 1;
	int low = 0, repeats = 0, empty = 0, shutdown = 0, last = 100, low_pct = -1, empty_pct = -1;
	uint32_t empty_at = 0, off_at = 0, low_at = 0, first_low = 0, below_at = 0;
	bool below = false;
	const int step_k = 1000 * 1000 / (4 * 3600 / 2);

	gauge_init(&g, &prof);
	policy_init(&p, &cfg, now);
	for (int used_k = 0; curve_mv(used_k) > 3300 && !shutdown; used_k += step_k) {
		seed = seed * 1103515245u + 12345u;
		int noise = (int)((seed >> 16) % 41) - 20;
		if ((seed >> 8) % 50 == 0)
			noise -= 250; /* a load peak */
		add(&g, curve_mv(used_k) + noise, false, false);
		int pct = gauge_percent(&g);
		CHECK(pct <= last);
		last = pct;
		uint32_t act = policy_battery(&p, pct, gauge_empty(&g), false, now);
		if (g.median <= prof.cutoff_mv && !below)
			below_at = clock_ms;
		below = g.median <= prof.cutoff_mv;
		if (act & POLICY_ACT_ALERT_LOW) {
			low++;
			low_pct = pct;
			low_at = first_low = now;
		}
		if (act & POLICY_ACT_ALERT_EMPTY) {
			empty++;
			empty_pct = pct;
			empty_at = now;
			CHECK(below && clock_ms - below_at == GAUGE_EMPTY_HOLD_MS);
		}
		if (!empty)
			CHECK(!below || clock_ms - below_at < GAUGE_EMPTY_HOLD_MS);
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
	CHECK_INT(repeats, 1);
	CHECK(low_pct <= POLICY_LOW_PERCENT && low_pct > 0);
	CHECK_INT(empty, 1);
	CHECK(empty_pct <= 3);
	CHECK_INT(shutdown, 1);
	CHECK(off_at - empty_at >= POLICY_EMPTY_GRACE_MS &&
	        off_at - empty_at < POLICY_EMPTY_GRACE_MS + 200);
	CHECK_INT(policy_tick(&p, now + 100000), 0);
}

/* With a charger, the stock's 5 s tick (charging.md fact 41's statuses; battery.md facts 40-44). */
static void charge_tick_for(struct gauge *g, unsigned status, uint32_t ms) {
	for (uint32_t t = 0; t < ms; t += CHARGE_TICK_MS)
		gauge_charge_tick(g, status, false, CHARGE_TICK_MS);
}

static void test_charging_rules(void) {
	struct gauge g;
	gauge_init(&g, &prof);
	clock_ms = 0;
	int mid = 3500;
	while (gauge_capacity(&prof, mid) < 30)
		mid += 10;
	hold(&g, mid, false, false, 10000);
	int cap = g.capacity;
	CHECK(cap > GAUGE_PLUG_MIN_CAP && cap < GAUGE_PLUG_KEEP_CAP);
	/* Charger in: the plug-in capacity is the capacity, the voltage + 30 mV can't raise it. */
	add(&g, mid + 50, true, false);
	CHECK_INT(g.plugin, cap);
	/* Charging, 10 minutes with L at 4200 mV: the level is the plug-in capacity, which rises by 1 a
	   minute, not by the voltage. */
	for (int i = 0; i < 300; i++) {
		add(&g, 4200, true, false);
		if (i % 5 == 0)
			gauge_charge_tick(&g, 2, false, CHARGE_TICK_MS * 2);
	}
	CHECK_INT(g.capacity, cap + 10);
	/* Full after charging: 100, and no measurement while full. */
	charge_tick_for(&g, 3, 5 * 60000);
	CHECK_INT(g.capacity, 100);
	/* Charging again after full (the restart below 4000 mV): 100 again. */
	gauge_charge_tick(&g, 2, false, CHARGE_TICK_MS);
	CHECK_INT(g.capacity, 100);
	/* A measurement lowers it: L at 3800 mV after the averages caught up. */
	for (int i = 0; i < 300; i++)
		add(&g, 3800, true, false);
	charge_tick_for(&g, 2, GAUGE_MEASURE_MS);
	CHECK_INT(g.capacity, gauge_capacity(&prof, gauge_mv(&g)));
	CHECK(g.capacity < 100);
	/* Charger out: the capacity is kept. */
	int kept = g.capacity;
	add(&g, 3790, false, false);
	CHECK_INT(g.capacity, kept);

	/* A capacity below 7 becomes 7 at plug-in; charging keeps putting it back below 80 (fact 43).
	 */
	gauge_reset(&g);
	hold(&g, 3450, false, false, 10000);
	CHECK(g.capacity < GAUGE_PLUG_MIN_CAP);
	add(&g, 3450, true, false);
	CHECK_INT(g.capacity, gauge_capacity(&prof, 3450 + GAUGE_PLUG_MV) < GAUGE_PLUG_MIN_CAP
	                              ? gauge_capacity(&prof, 3450 + GAUGE_PLUG_MV)
	                              : GAUGE_PLUG_MIN_CAP);
	int plug = g.plugin;
	hold(&g, 3300, true, false, 60000);
	charge_tick_for(&g, 2, GAUGE_MEASURE_FAST_MS);
	/* At 10 or below a measurement runs every tick, after the put-back, so it lowers it. */
	int meas = gauge_capacity(&prof, gauge_mv(&g));
	CHECK_INT(g.capacity, meas < plug ? meas : plug);
	/* Paused (status 5): the measurement lowers it and nothing puts it back. */
	charge_tick_for(&g, 5, GAUGE_MEASURE_FAST_MS);
	CHECK(g.capacity <= plug);
}

/* The cut-offs from the drop in transmit bursts (battery.md facts 48-51). */
static struct power_battery_cutoffs learn(int from, int drop, unsigned int band, unsigned int pcl,
        int dk) {
	struct power_battery_cutoffs c = {prof.cutoff_mv, (uint16_t)from};
	c = cutoff_learn(&prof, c, &(struct cutoff_drop){drop, (uint8_t)band, (uint8_t)pcl}, dk);
	CHECK(c.loaded >= prof.cutoff_floor_mv && c.loaded <= prof.adapt.loaded_max_mv);
	CHECK(c.idle >= prof.adapt.idle_min_mv && c.idle <= prof.adapt.idle_max_mv);
	CHECK(c.idle > c.loaded || c.idle == prof.cutoff_mv);
	return c;
}

static void test_cutoffs(void) {
	const struct power_battery_adapt *a = &prof.adapt;
	const int def = a->loaded_mv;
	const struct power_battery_cutoffs board = {prof.cutoff_mv, a->loaded_mv};
	struct power_battery_cutoffs c;

	/* The start: kept within the limits, else both of the board's. */
	c = cutoff_start(&prof, (struct power_battery_cutoffs){3597, 3530});
	CHECK_INT(c.idle, 3597);
	CHECK_INT(c.loaded, 3530);
	const struct power_battery_cutoffs bad[] = {{0, 0}, {0xFFFF, 0xFFFF},
	        {3597, prof.cutoff_floor_mv - 1}, {3597, a->loaded_max_mv + 1}, {a->idle_min_mv - 1, 3400},
	        {a->idle_max_mv + 1, 3400}};
	for (unsigned int i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		c = cutoff_start(&prof, bad[i]);
		CHECK_INT(c.idle, board.idle);
		CHECK_INT(c.loaded, board.loaded);
	}
	c = cutoff_unpack(cutoff_pack((struct power_battery_cutoffs){3597, 3530}));
	CHECK_INT(c.idle, 3597);
	CHECK_INT(c.loaded, 3530);
	CHECK_INT(cutoff_unpack(0).idle, 0);

	/* At the highest level the drop itself; a warm battery needs less above it than a cold one. */
	int drop = a->drop_low[0] + 40;
	c = learn(def, drop, 0, 5, 2980);
	CHECK_INT(c.loaded, 3110 + drop);
	CHECK_INT(learn(def, drop, 3, 5, 2980).loaded, 3110 + drop);
	CHECK_INT(learn(def, a->drop_low[1] + 20, 1, 0, 2980).loaded, 3110 + a->drop_low[1] + 20);
	CHECK(learn(def, drop, 0, 5, 2730).idle > c.idle);
	CHECK(learn(def, drop, 0, 5, 3130).idle < c.idle);
	CHECK_INT(learn(def, drop, 0, 5, 2000).idle, learn(def, drop, 0, 5, 2630).idle);
	/* At a lower one what the highest would drop. */
	CHECK_INT(learn(def, drop / 2, 0, 9, 2980).loaded, 3110 + drop / 2 * a->drop[0][0] / a->drop[0][4]);
	/* Too low a level, too small or too big a drop: the present one stays, or sinks to itself. */
	CHECK_INT(learn(def, 100, 0, 11, 2980).loaded, def);
	CHECK_INT(learn(def, 14, 0, 5, 2980).loaded, def);
	CHECK_INT(learn(def, a->drop_max[0], 0, 5, 2980).loaded, def);
	CHECK_INT(learn(def, -30, 0, 5, 2980).loaded, def);
	/* A small drop lowers it slowly, down to the board's floor. */
	c = learn(def, 60, 0, 5, 2980);
	CHECK_INT(c.loaded, (7 * def + 3110 + 60) / 8);
	for (int i = 0; i < 100; i++)
		c = cutoff_learn(&prof, c, &(struct cutoff_drop){60, 0, 5}, 2980);
	CHECK_INT(c.loaded, prof.cutoff_floor_mv);
	/* An extrapolation above the limit: the default, as the stock. */
	CHECK_INT(learn(def, a->drop_max[0] - 1, 0, 10, 2980).loaded, def);
	/* No band, or a board that doesn't adapt. */
	CHECK_INT(cutoff_learn(&prof, board, &(struct cutoff_drop){drop, 0xFF, 5}, 2980).loaded, def);
	struct power_battery_profile fixed = prof;
	fixed.adapt.loaded_mv = 0;
	CHECK_INT(
	        cutoff_learn(&fixed, board, &(struct cutoff_drop){drop, 0, 5}, 2980).idle, board.idle);

	/* The stock's block: the pair of the band it used last. */
	uint8_t block[0x4C] = {0};
	block[0x3C] = 0x0D, block[0x3D] = 0x0E, block[0x3E] = 0xCA, block[0x3F] = 0x0D, block[0x4A] = 1;
	power_battery_cutoffs_parse(block, sizeof(block), &c);
	CHECK_INT(c.idle, 3597);
	CHECK_INT(c.loaded, 3530);
	power_battery_cutoffs_parse(block, sizeof(block) - 1, &c);
	CHECK_INT(c.idle, 0);
	block[0x4A] = 4;
	power_battery_cutoffs_parse(block, sizeof(block), &c);
	CHECK_INT(c.idle, 0);

	/* The gauge is empty at rest at the adapted one. */
	struct gauge g;
	gauge_init(&g, &prof);
	g.prof.cutoff_mv = 3597;
	clock_ms = 0;
	hold(&g, 3595, false, false, 2 * GAUGE_EMPTY_HOLD_MS);
	CHECK(g.empty);
}

/* The stock's step every 5 s with the session's last drop, on a call or not (battery.md fact 48).
 */
static struct power_battery_cutoffs steps(
        struct cutoff_follow *f, struct power_battery_cutoffs c, int drop, int dk, int n) {
	for (int i = 0; i < n; i++) {
		if (drop >= 0)
			cutoff_drop_add(f, (struct cutoff_drop){drop, 0, 5});
		cutoff_follow(f, &prof, &c, dk, NULL);
	}
	return c;
}

static void test_cutoff_follow(void) {
	const struct power_battery_adapt *a = &prof.adapt;
	const struct power_battery_cutoffs high = {
	        (uint16_t)(a->loaded_max_mv - 100), (uint16_t)(a->loaded_max_mv - 200)};
	struct cutoff_follow f = {0};

	/* No bursts yet in this session: the pair of the start stays, whatever the temperature. */
	struct power_battery_cutoffs c = steps(&f, high, -1, 2980, 5);
	c = steps(&f, c, -1, 2630, 5);
	CHECK_INT(c.idle, high.idle);
	CHECK_INT(c.loaded, high.loaded);

	/* A call with small drops: two thirds of the way in 40 s, and the rest after it. */
	const int small = prof.cutoff_floor_mv - 3110 + 20, goal = 3110 + small;
	f = (struct cutoff_follow){0};
	c = steps(&f, high, small, 2980, 2 + 9);
	CHECK(c.loaded - goal <= (high.loaded - goal) / 3);
	c = steps(&f, c, -1, 2980, 60);
	CHECK(c.loaded - goal <= 8);

	/* The phone cools after the call: the idle one rises with it, without another burst. */
	struct power_battery_cutoffs warm = c;
	c = steps(&f, c, -1, 2730, 5);
	CHECK_INT(c.loaded, warm.loaded);
	CHECK(c.idle >= warm.idle + 40);
	c = steps(&f, c, -1, 2980, 5);
	CHECK_INT(c.idle, warm.idle);

	/* One wrong temperature, one drop far too large or too small: nothing. */
	const struct cutoff_drop usual = {a->drop_low[0] + 30, 0, 5};
	f = (struct cutoff_follow){0};
	c = steps(&f, high, usual.mv, 2980, 5);
	const struct power_battery_cutoffs was = c;
	c = steps(&f, c, -1, 2630, 1);
	CHECK_INT(c.idle, was.idle);
	c = steps(&f, c, -1, 2980, 3);
	for (int wrong = 0; wrong < 3; wrong++) {
		cutoff_drop_add(
		        &f, (struct cutoff_drop){(int[]){a->drop_max[0] - 1, 20, -300}[wrong], 0, 5});
		c = steps(&f, c, -1, 2980, 30); /* also as the last of the call */
		CHECK_INT(c.idle, was.idle);
		CHECK_INT(c.loaded, was.loaded);
		c = steps(&f, c, usual.mv, 2980, 3);
	}
}

/* The gauge's state across a restart (battery.md fact 47). */
static int restart_at(int32_t saved, int first, int then, bool plugged) {
	struct gauge g;
	gauge_init(&g, &prof);
	gauge_restore(&g, saved);
	clock_ms = 0;
	add(&g, first, plugged, false);
	for (int i = 0; i < GAUGE_WINDOW; i++)
		add(&g, then, plugged, false);
	return g.capacity;
}

static void test_restart(void) {
	struct gauge g;
	gauge_init(&g, &prof);
	CHECK_INT(gauge_pack(&g), 0);
	clock_ms = 0;
	hold(&g, 3800, false, false, 60000);
	g.capacity -= 10; /* the level went down under load; the rested voltage says more */
	int cap = g.capacity, volt = gauge_capacity(&prof, 3800);
	int32_t s = gauge_pack(&g);
	CHECK(s > 0);
	CHECK_INT(restart_at(0, 3800, 3800, false), volt);
	CHECK_INT(restart_at(s, 3800, 3800, false), cap);
	/* A bad first reading neither decides nor loses the kept level. */
	CHECK_INT(restart_at(s, 2729, 3800, false), cap);
	/* A little lower: the voltage's level, as at any measurement. */
	int lower = 3800;
	while (gauge_capacity(&prof, lower) > cap - 5)
		lower--;
	CHECK_INT(restart_at(s, lower, lower, false), gauge_capacity(&prof, lower));
	/* Another battery, or one charged elsewhere: more than 25 points up, the voltage's. */
	int up = 3800;
	while (gauge_capacity(&prof, up) <= volt + GAUGE_KEEP_RISE)
		up++;
	CHECK_INT(restart_at(s, up - 1, up - 1, false), cap);
	CHECK_INT(restart_at(s, up, up, false), gauge_capacity(&prof, up));
	/* Saved with a charger in, its voltage says nothing: kept. */
	add(&g, 4150, true, false);
	int plug = g.capacity;
	CHECK_INT(restart_at(gauge_pack(&g), up, up, false), plug);
	/* Started with the charger in, L well above the battery's: the level doesn't follow it. */
	CHECK_INT(restart_at(gauge_pack(&g), 4150, 4150, true), plug);
	/* Nonsense in the file. */
	CHECK_INT(restart_at(-1, 3800, 3800, false), volt);
	CHECK_INT(restart_at(0x7F, 3800, 3800, false), volt);
	CHECK_INT(restart_at(INT32_MAX, 3800, 3800, false), volt);
	/* A save at each step of ten, not at each point. */
	int step = gauge_save_step(&g), steps = 0;
	for (int c = 100; c >= 0; c--) {
		g.capacity = c;
		steps += gauge_save_step(&g) != step;
		step = gauge_save_step(&g);
	}
	CHECK(steps <= 11);
}

/* The plug-in capacity while charging (battery.md fact 43), and what is left of it at an unplug. */
static void test_plugin_rise(void) {
	struct gauge g;
	struct policy p;
	struct powerd_battery b = {.charge = POWERD_CHARGE_NONE};
	uint32_t t = 0;
	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	/* Nearly empty, an hour of charge, unplugged: neither low nor back at the plug-in value. */
	policy_sample(&p, &g, &b, 3620, POWER_CHARGER_NONE, false, t);
	b.charge = POWERD_CHARGE_ACTIVE;
	for (int i = 0; i < 3600 / 5; i++) {
		t += CHARGE_TICK_MS;
		policy_sample(&p, &g, &b, 3950, POWER_CHARGER_CHARGER, false, t);
		gauge_charge_tick(&g, 2, false, CHARGE_TICK_MS);
	}
	CHECK(g.capacity >= 60 && g.capacity <= 67);
	b.charge = POWERD_CHARGE_NONE;
	uint32_t act = 0;
	for (int i = 0; i < 60; i++)
		act |= policy_sample(&p, &g, &b, 3880, POWER_CHARGER_NONE, false, t += CHARGE_TICK_MS);
	CHECK_INT(act & POLICY_ACT_ALERT_LOW, 0);
	CHECK(b.percent > POLICY_LOW_PERCENT);
	/* What the voltage doesn't bear is measured away. */
	CHECK(g.capacity <= gauge_capacity(&prof, 3950));

	/* It stops at 80, near the target it is 81, and a higher capacity stays. */
	gauge_reset(&g);
	clock_ms = 0;
	hold(&g, 3900, false, false, 10000);
	add(&g, 4200, true, false);
	charge_tick_for(&g, 2, 85 * 60000);
	CHECK_INT(g.plugin, GAUGE_PLUG_KEEP_CAP);
	gauge_charge_tick(&g, 2, true, CHARGE_TICK_MS);
	CHECK_INT(g.plugin, GAUGE_PLUG_NEAR_CAP);
	g.capacity = 90;
	gauge_charge_tick(&g, 2, true, CHARGE_TICK_MS);
	CHECK_INT(g.plugin, 90);
	/* Neither waiting nor paused raises it, and after a pause it starts at the capacity. */
	g.capacity = 40;
	charge_tick_for(&g, 5, 10 * 60000);
	CHECK_INT(g.plugin, 90);
	int cap = g.capacity;
	gauge_charge_tick(&g, 2, false, CHARGE_TICK_MS);
	CHECK_INT(g.plugin, cap);
	CHECK_INT(g.capacity, cap);

	/* Where "near" begins and ends. */
	struct charge c = {.state = POWERD_CHARGE_ACTIVE, .step = {.target = 4200, .e = -61}};
	CHECK(!charge_near_target(&c));
	c.step.e = -60;
	CHECK(charge_near_target(&c));
	c.step.pulse_l = true;
	CHECK(!charge_near_target(&c));
	c.step.pulse_l = false;
	c.step.e = 10;
	CHECK(!charge_near_target(&c));
	c.step = (struct charge_step){0}; /* another path */
	CHECK(!charge_near_target(&c));
}

/* The EL71 of 2026-11-17: a nearly empty battery plugged in, the readings in pulses at
   4210-4393 mV showed 98 %. With the cycle's L and the stock's rules the level stays at the
   plug-in capacity; after a fault (status 4) the falling readings lower it, and the alerts
   come as without a charger (aadc2c16). */
static void test_fault_discharge(void) {
	struct gauge g;
	struct policy p;
	struct powerd_battery b = {.charge = POWERD_CHARGE_NONE};
	enum power_charger source = POWER_CHARGER_CHARGER;
	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	policy_sample(&p, &g, &b, 3620, POWER_CHARGER_NONE, false, 0);
	int plugged = b.percent;
	b.charge = POWERD_CHARGE_ACTIVE;
	uint32_t t = 2000;
	for (int i = 0; i < 70; i++, t += 2000) {
		policy_sample(&p, &g, &b, 4210 + i * 183 / 70, source, true, t);
		if (i % 5 == 4)
			gauge_charge_tick(&g, 2, false, CHARGE_TICK_MS * 2);
	}
	CHECK(b.charging && g.supply == GAUGE_SUPPLIED);
	/* The plug-in capacity (fact 42: 7, then the measurement at + 30 mV lowers it), never the
	   in-pulse voltage's 98 %. */
	CHECK_INT(g.capacity, g.plugin);
	CHECK(g.plugin <= GAUGE_PLUG_MIN_CAP + 2 && gauge_percent(&g) <= plugged + 5);

	b.charge = POWERD_CHARGE_FAULT;
	policy_sample(&p, &g, &b, 3890, source, true, t);
	CHECK_INT(b.charger, source);
	CHECK(!b.charging && g.supply == GAUGE_FAULT);
	bool low = false;
	for (int i = 1; i <= 240; ++i) {
		t += 2000;
		policy_sample(&p, &g, &b, 3890 - i * 551 / 240, source, true, t);
		if (i % 5 == 0)
			gauge_charge_tick(&g, 4, false, CHARGE_TICK_MS * 2);
		b.percent = (uint8_t)gauge_percent(&g);
		low |= policy_battery(&p, b.percent, gauge_empty(&g), false, t) & POLICY_ACT_ALERT_LOW ||
		       b.alert == POWERD_ALERT_LOW;
	}
	CHECK(low);
	for (int i = 1; i <= 30; ++i)
		policy_sample(&p, &g, &b, prof.cutoff_floor_mv, source, true, t + i * 2000);
	t += 60000;
	CHECK(p.empty_due && b.alert == POWERD_ALERT_EMPTY);
	policy_sample(&p, &g, &b, -EIO, source, true, t);
	CHECK(!b.charging && p.empty_due);
	CHECK(policy_tick(&p, t + POLICY_EMPTY_GRACE_MS) & POLICY_ACT_SHUTDOWN);
}

/* The battery collapses in transmit bursts (doc/hw/battery.md fact 46): off at once, both limits needed,
   never with a supply that charges. */
static void test_collapse(void) {
	static const struct {
		int low, high;
		bool off;
	} v[] = {{3050, 3509, true}, {2700, 3300, true}, {3051, 3509, false}, {3050, 3510, false},
	        {3050, 3900, false}};
	for (unsigned k = 0; k < sizeof(v) / sizeof(v[0]); k++)
		for (int supplied = 0; supplied < 2; supplied++) {
			struct gauge g;
			struct policy p;
			struct powerd_battery b = {.charge = POWERD_CHARGE_ACTIVE};
			uint32_t t = 0;
			policy_init(&p, &cfg, 0);
			gauge_init(&g, &prof);
			for (int i = 0; i < 3; i++, t += 5000)
				policy_sample(&p, &g, &b, v[k].high,
				        supplied ? POWER_CHARGER_CHARGER : POWER_CHARGER_NONE, true, t);
			CHECK(!gauge_empty(&g));
			bool off = v[k].off && !supplied;
			uint32_t act = policy_collapse(&p, &g, &b, v[k].low, v[k].high);
			CHECK_INT(!!(act & POLICY_ACT_SHUTDOWN), off);
			CHECK_INT(!!(act & POLICY_ACT_ALERT_EMPTY), 0);
			CHECK_INT(gauge_empty(&g), off);
			CHECK_INT(b.alert == POWERD_ALERT_EMPTY, off);
			if (!off)
				continue;
			CHECK_INT(b.percent, 0);
			/* Once; the next reading starts no countdown on top. */
			CHECK_INT(policy_collapse(&p, &g, &b, v[k].low, v[k].high), 0);
			act = policy_sample(&p, &g, &b, v[k].high, POWER_CHARGER_NONE, true, t + 5000);
			CHECK_INT(act & (POLICY_ACT_ALERT_EMPTY | POLICY_ACT_ALERT_LOW), 0);
			CHECK_INT(policy_tick(&p, t + 5000 + POLICY_EMPTY_GRACE_MS) & POLICY_ACT_SHUTDOWN, 0);
		}
}

/* The highest reading between bursts of the last 30 s decides (fact 46). */
static void test_rested(void) {
	struct policy p;
	policy_init(&p, &cfg, 0);
	uint32_t t = 0;
	for (unsigned int i = 0; i < POLICY_RESTED; i++, t += 5000) {
		CHECK_INT(policy_rested_high(&p), -1);
		policy_rested(&p, i == 0 ? 3600 : 3400 + (int)i, t);
	}
	CHECK_INT(policy_rested_high(&p), 3600);
	policy_rested(&p, 3300, t);
	CHECK_INT(policy_rested_high(&p), 3405);
	/* The start's readings, 400 ms apart, are no 30 s. */
	policy_rested_forget(&p);
	for (unsigned int i = 0; i < 2 * POLICY_RESTED; i++, t += 400)
		policy_rested(&p, 3400, t);
	CHECK_INT(policy_rested_high(&p), -1);
	policy_rested_forget(&p);
	CHECK_INT(policy_rested_high(&p), -1);

	struct gauge g;
	struct powerd_battery b = {.charge = POWERD_CHARGE_NONE};
	gauge_init(&g, &prof);
	CHECK_INT(policy_collapse(&p, &g, &b, 2900, -1), 0);
	CHECK_INT(policy_detach_ms(&b), POLICY_DETACH_MS);
	CHECK(policy_collapse(&p, &g, &b, 2900, 3400) & POLICY_ACT_SHUTDOWN);
	CHECK_INT(policy_detach_ms(&b), POLICY_DETACH_EMPTY_MS);
}

/* Owner decision S3 (D119): a supply that charges nothing (USB from a PC, a paused charger, a phone
   whose stock charging isn't decoded) keeps the empty alert and the switch-off. */
static void test_inhibited_supply(void) {
	static const uint8_t reasons[] = {
	        POWERD_CHARGE_UNSUPPORTED, POWERD_CHARGE_TEMPERATURE, POWERD_CHARGE_NO_VOLTAGE};
	for (unsigned k = 0; k < sizeof(reasons); k++) {
		struct gauge g;
		struct policy p;
		enum power_charger source = k == 0 ? POWER_CHARGER_USB : POWER_CHARGER_CHARGER;
		struct powerd_battery b = {.charge = POWERD_CHARGE_INHIBITED, .charge_reason = reasons[k]};
		policy_init(&p, &cfg, 0);
		gauge_init(&g, &prof);
		uint32_t t = 0;
		for (int i = 0; i <= 30; i++, t += 2000)
			policy_sample(&p, &g, &b, prof.cutoff_floor_mv, source, true, t);
		CHECK_INT(b.charger, source);
		CHECK(!b.charging && g.supply == GAUGE_FAULT);
		CHECK(gauge_empty(&g) && p.empty_due && b.alert == POWERD_ALERT_EMPTY);
		CHECK(policy_tick(&p, t + POLICY_EMPTY_GRACE_MS) & POLICY_ACT_SHUTDOWN);
	}
	/* Waiting for a start, charging or full: supplied, no alert. */
	struct gauge g;
	struct policy p;
	struct powerd_battery b = {.charge = POWERD_CHARGE_WAIT};
	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	for (uint32_t t = 0; t <= 60000; t += 2000)
		policy_sample(&p, &g, &b, prof.cutoff_floor_mv, POWER_CHARGER_CHARGER, true, t);
	CHECK(b.charging && !p.empty_due && b.alert == POWERD_ALERT_NONE);
}

/* The gauge fed as powerd's sample() does it: from the sampler's cycle or a reading of its own. */
static int alerts_with_dip(enum power_charger source, uint8_t state, uint8_t reason, int steady,
        int dip, int dip_ms) {
	struct gauge g;
	struct policy p;
	struct amc a;
	struct powerd_battery b = {.charge = state, .charge_reason = reason};
	int worst = POWERD_ALERT_NONE;

	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	amc_init(&a, state == POWERD_CHARGE_INHIBITED ? AMC_SLOW_MS : AMC_FAST_MS, 0);
	for (uint32_t t = 0; t < 180000; t += 5) {
		int mv = (int)t >= 61000 && (int)t < 61000 + dip_ms ? dip : steady;
		amc_sample(&a, mv, false, false, CHARGE_REST_NONE);
		amc_end(&a, t);
		if (t % 5000)
			continue;
		bool cycle = policy_reads_cycle(source, state, reason) && a.last.n;
		policy_sample(&p, &g, &b, cycle ? a.last.low : mv, source, false, t);
		if (b.alert > worst)
			worst = b.alert;
	}
	return worst;
}

/* One low conversion (a transmit burst on an aged battery) with a supply that gives nothing isn't
   an empty battery (M50); a battery that stays low is, in every such state. */
static void test_dip_with_supply(void) {
	int floor = prof.cutoff_floor_mv;
	static const struct {
		enum power_charger source;
		uint8_t state, reason;
	} idle[] = {{POWER_CHARGER_USB, POWERD_CHARGE_INHIBITED, POWERD_CHARGE_UNSUPPORTED},
	        {POWER_CHARGER_CHARGER, POWERD_CHARGE_INHIBITED, POWERD_CHARGE_TEMPERATURE},
	        {POWER_CHARGER_CHARGER, POWERD_CHARGE_WAIT, POWERD_CHARGE_TEMPERATURE},
	        {POWER_CHARGER_CHARGER, POWERD_CHARGE_FAULT, POWERD_CHARGE_TIMEOUT}};

	for (unsigned i = 0; i < sizeof(idle) / sizeof(idle[0]); i++) {
		CHECK_INT(alerts_with_dip(idle[i].source, idle[i].state, idle[i].reason, 3800, floor - 10, 5),
		        POWERD_ALERT_NONE);
		CHECK_INT(alerts_with_dip(
		                  idle[i].source, idle[i].state, idle[i].reason, 3800, floor - 10, 60000),
		        POWERD_ALERT_EMPTY);
	}
	CHECK(policy_reads_cycle(POWER_CHARGER_CHARGER, POWERD_CHARGE_ACTIVE, POWERD_CHARGE_OK));
	CHECK(policy_reads_cycle(POWER_CHARGER_CHARGER, POWERD_CHARGE_FULL, POWERD_CHARGE_OK));
	CHECK(policy_reads_cycle(POWER_CHARGER_CHARGER, POWERD_CHARGE_WAIT, POWERD_CHARGE_OK));
	CHECK(!policy_reads_cycle(POWER_CHARGER_NONE, POWERD_CHARGE_NONE, POWERD_CHARGE_OK));
}

/* A charger plugged into a phone with a warm battery (L49): no current until it cools, so the
   alerts and the switch-off come as without it, and once it cools it charges and they stop. */
static void test_wait_for_cooling(void) {
	struct gauge g;
	struct policy p;
	struct charge c;
	struct powerd_battery b = {0};
	uint32_t t = 0;
	/* 4 °C below the top: inside the window, too warm for a start (CHARGE_START_DK). */
	struct charge_in in = {.temp_ok = true,
	        .dk = CHARGE_TB_MAX_DK + CHARGE_TB_OFFSET_DK - 40,
	        .q = CHARGE_Q_MAX,
	        .cycle = {.rest_min = CHARGE_REST_NONE, .low_rest = CHARGE_REST_NONE}};

	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	charge_init(&c);
	charge_present(&c, POWER_CHARGER_CHARGER, true);
	bool low = false;
	for (int mv = 3700; !p.empty_due && mv > 3000; mv--, t += CHARGE_TICK_MS) {
		in.cycle.high = in.cycle.low = mv;
		charge_tick(&c, &in, t);
		CHECK_INT(c.state, POWERD_CHARGE_WAIT);
		CHECK_INT(charge_output(&c), 0);
		b.charge = c.state;
		b.charge_reason = c.reason;
		gauge_charge_tick(&g, charge_status(&c), charge_near_target(&c), CHARGE_TICK_MS);
		policy_sample(&p, &g, &b, mv, POWER_CHARGER_CHARGER, false, t);
		CHECK(!b.charging);
		low |= b.alert == POWERD_ALERT_LOW;
	}
	CHECK(low && p.empty_due);
	in.dk -= 60;
	charge_tick(&c, &in, t);
	CHECK_INT(c.state, POWERD_CHARGE_ACTIVE);
	CHECK_INT(c.reason, POWERD_CHARGE_OK);
	b.charge = c.state;
	b.charge_reason = c.reason;
	policy_sample(&p, &g, &b, in.cycle.low, POWER_CHARGER_CHARGER, false, t);
	CHECK(b.charging && !p.empty_due);
}

static void test_charger_adc_failure(void) {
	for (int source = POWER_CHARGER_CHARGER; source <= POWER_CHARGER_USB; source++) {
		struct gauge g;
		struct policy p;
		struct powerd_battery b = {0};
		uint32_t now = GAUGE_FLOOR_HOLD_MS;
		int mv = prof.cutoff_floor_mv;

		policy_init(&p, &cfg, 0);
		gauge_init(&g, &prof);
		policy_sample(&p, &g, &b, mv, POWER_CHARGER_NONE, true, 0);
		policy_sample(&p, &g, &b, mv, POWER_CHARGER_NONE, true, now);
		CHECK(p.empty_due && b.alert == POWERD_ALERT_EMPTY);

		/* A missed reading alone must not cancel the shutdown. */
		policy_sample(&p, &g, &b, -EIO, POWER_CHARGER_NONE, true, now + 1);
		CHECK(p.empty_due && b.alert == POWERD_ALERT_EMPTY);
		gauge_reset(&g);
		uint32_t act = policy_sample(&p, &g, &b, -EIO, source, true, now + 2);
		CHECK_INT(act, POLICY_ACT_LEVEL);
		CHECK_INT(b.charger, source);
		CHECK(b.charging && !p.empty_due && b.alert == POWERD_ALERT_NONE);
		CHECK_INT(b.raw_mv, mv);
		CHECK_INT(g.n, 0);
		CHECK_INT(policy_tick(&p, now + POLICY_EMPTY_GRACE_MS) & POLICY_ACT_SHUTDOWN, 0);
		policy_sample(&p, &g, &b, -EIO, POWER_CHARGER_NONE, false, now + 16000);
		CHECK(!b.charging && b.alert == POWERD_ALERT_NONE);
		policy_sample(&p, &g, &b, 3900, POWER_CHARGER_NONE, false, now + 18000);
		CHECK_INT(b.mv, 3900);
		CHECK(!b.loaded && !p.empty_due);
	}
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
	/* Empty straight from full (a fake reading) skips the low dialog; back above the cut-off the
	   switch-off is cancelled. */
	policy_init(&p, &cfg, now);
	CHECK_INT(policy_battery(&p, 2, true, false, now), POLICY_ACT_ALERT_EMPTY | POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 5, false, false, now), POLICY_ACT_LEVEL);
	CHECK(!p.empty_due);
	CHECK_INT(p.alert, POWERD_ALERT_LOW);
	CHECK_INT(policy_wait_ms(&p, now) < UINT32_MAX, 1);
	/* A low level above the cut-off is only low, down to 0 % (facts 19-21: the stock's level 0
	   raises its low message, only the cut-off its empty one). */
	policy_init(&p, &cfg, now);
	CHECK_INT(policy_battery(&p, 3, false, false, now), POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 0, false, false, now), 0);
	CHECK(!p.empty_due);
	CHECK_INT(policy_tick(&p, now + 60000) & POLICY_ACT_SHUTDOWN, 0);
}

/* The S68's emulated battery (the emulator's BATTERY peripheral: 3700 mV through the
   phone's calibration reads 3631 mV) is low, not empty: the stock S68 shows 2 % there and runs
   on. The owner's S68 with a new battery read 3895 mV at rest, 76 %. */
static void test_s68_readings(void) {
#if FW89_IMAGE_HAS_S68
	struct gauge g;
	struct policy p;

	gauge_init(&g, &prof);
	policy_init(&p, &cfg, clock_ms);
	add(&g, 3631, false, false);
	CHECK_INT(gauge_percent(&g), 3);
	CHECK(!gauge_empty(&g));
	CHECK_INT(policy_battery(&p, gauge_percent(&g), gauge_empty(&g), false, clock_ms),
	        POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	for (int i = 0; i < 300; i++) {
		add(&g, 3631, false, i >= 5);
		CHECK_INT(policy_battery(&p, gauge_percent(&g), gauge_empty(&g), false, clock_ms) &
		                  POLICY_ACT_ALERT_EMPTY,
		        0);
		CHECK_INT(policy_tick(&p, clock_ms) & POLICY_ACT_SHUTDOWN, 0);
	}
	gauge_reset(&g);
	add(&g, 3895, false, false);
	CHECK_INT(gauge_percent(&g), 76);
#endif
}

/* A single reminder, including when the backlight timers are inhibited. */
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
	CHECK_INT(policy_wait_ms(&p, now), UINT32_MAX);
	now += 10 * POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_tick(&p, now) & POLICY_ACT_ALERT_LOW, 0);
	/* A brief charge below the threshold cannot buy a third warning. */
	CHECK_INT(policy_battery(&p, 9, false, true, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 8, false, false, now + 1000), POLICY_ACT_LEVEL);
	CHECK_INT(policy_wait_ms(&p, now + 1000), UINT32_MAX);
	now += 2 * POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_tick(&p, now) & POLICY_ACT_ALERT_LOW, 0);
	/* Recovery re-arms both warnings. Charging postpones a pending reminder. */
	CHECK_INT(policy_battery(&p, 20, false, false, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 10, false, false, now), POLICY_ACT_ALERT_LOW | POLICY_ACT_LEVEL);
	CHECK_INT(policy_battery(&p, 9, false, true, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_wait_ms(&p, now), UINT32_MAX);
	now += 2 * POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_tick(&p, now) & POLICY_ACT_ALERT_LOW, 0);
	CHECK_INT(policy_battery(&p, 8, false, false, now), POLICY_ACT_LEVEL);
	CHECK_INT(policy_wait_ms(&p, now), POLICY_LOW_REPEAT_MS);
	CHECK_INT(policy_tick(&p, now + POLICY_LOW_REPEAT_MS) & POLICY_ACT_ALERT_LOW,
	        POLICY_ACT_ALERT_LOW);
	CHECK_INT(policy_wait_ms(&p, now + POLICY_LOW_REPEAT_MS), UINT32_MAX);
	/* Once empty, no more "Battery low". */
	now += POLICY_LOW_REPEAT_MS;
	CHECK_INT(policy_battery(&p, 3, true, false, now) & POLICY_ACT_ALERT_EMPTY,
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
	CHECK_INT(policy_wait_ms(&p, now + 30000), POLICY_DIM_MS - 7 * 28);
	for (unsigned int pwm = 7; pwm; pwm--) {
		uint32_t step = now + 35000 - pwm * 28;
		CHECK_INT(policy_tick(&p, step - 1), 0);
		CHECK_INT(policy_tick(&p, step), POLICY_ACT_BACKLIGHT);
		CHECK_INT(p.dim_pwm, pwm);
		CHECK_INT(policy_wait_ms(&p, step), 28);
		CHECK_INT(policy_tick(&p, step), 0);
	}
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
	CHECK_INT(policy_tick(&p, now + 54950), POLICY_ACT_BACKLIGHT);
	CHECK_INT(p.dim_pwm, 2);
	CHECK_INT(policy_activity(&p, now + 54951), POLICY_ACT_SCREEN);
	CHECK_INT(policy_level(&p), 5);
	CHECK_INT(policy_tick(&p, now + 55000), 0);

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
	CHECK(!policy_backlight_result(&p, -EPERM, true, now + 10000));
	CHECK_INT(policy_wait_ms(&p, now + 10000), POLICY_DIM_MS);
	CHECK_INT(policy_tick(&p, now + 14990), 0);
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
	/* An alarm's start only rings, and never on an empty battery: it switches off at once, or
	   charges. */
	CHECK_INT(policy_start_mode(POWER_START_ALARM, false, 3800, min), POWERD_MODE_ALARM);
	CHECK_INT(policy_start_mode(POWER_START_ALARM, true, 3800, min), POWERD_MODE_ALARM);
	CHECK_INT(policy_start_mode(POWER_START_ALARM, false, min, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_ALARM, true, min, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_min(POWER_START_ALARM, min, min + 397), min + 397);
	CHECK_INT(policy_start_min(POWER_START_ALARM, min, 0), min);
	CHECK_INT(policy_start_min(POWER_START_KEY, min, min + 397), min);
	/* S68: charger boot latched, then removal before the first powerd sample. */
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, false, 3789, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, false, 3000, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, false, 0, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, true, 3800, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_CHARGER, true, 3000, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_KEY, true, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, min, min), -1);
	CHECK_INT(policy_start_mode(POWER_START_KEY, true, min, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, min + 1, min), POWERD_MODE_NORMAL);
	/* A restart with a cable in is no charger start (M51); an empty battery still is one that only
	   charges, or switches off without a supply. */
	CHECK_INT(policy_start_reason(POWER_START_CHARGER, false, false), POWER_START_CHARGER);
	CHECK_INT(policy_start_reason(POWER_START_KEY, false, false), POWER_START_KEY);
	CHECK_INT(policy_start_reason(POWER_START_KEY, true, false), POWER_START_CHARGER);
	/* One that fires during a restart rings in the phone that was on. */
	CHECK_INT(policy_start_reason(POWER_START_ALARM, false, true), POWER_START_KEY);
	CHECK_INT(policy_start_reason(POWER_START_ALARM, false, false), POWER_START_ALARM);
	CHECK_INT(policy_start_reason(POWER_START_ALARM, true, false), POWER_START_CHARGER);
	enum power_start again = policy_start_reason(POWER_START_CHARGER, false, true);
	CHECK_INT(policy_start_mode(again, true, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(again, false, 3800, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(again, true, min, min), POWERD_MODE_CHARGE);
	CHECK_INT(policy_start_mode(again, false, min, min), -1);
	/* A broken measurement doesn't switch the phone off. */
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, 0, min), POWERD_MODE_NORMAL);
	CHECK_INT(policy_start_mode(POWER_START_KEY, false, POLICY_PLAUSIBLE_MV - 1, min),
	        POWERD_MODE_NORMAL);
	CHECK_STR(policy_screen_name(POWERD_SCREEN_DIM), "dim");
	CHECK_STR(policy_alert_name(POWERD_ALERT_EMPTY), "empty");
	CHECK_STR(policy_alert_name(7), "?");
}

/*
 * The backlight as powerd's apply() sets it, on a display whose writes can fail. The owner's
 * S75 (2026-12-11): brightness 1, so on, dim and on again all have level 1; after "screen off"
 * a key logged "screen on level=1" but the backlight stayed dark until the level was changed.
 */
static int hw_level;
static int set_fails;
static int set_err;
static int sets;

static int fake_set(unsigned int level) {
	sets++;
	if (set_fails > 0) {
		set_fails--;
		return set_err;
	}
	hw_level = (int)level;
	return 0;
}

static bool logged;

static void apply_bl(struct policy *p, uint32_t act, uint32_t now) {
	logged = false;
	if (act & POLICY_ACT_SCREEN)
		logged = policy_backlight_result(p, fake_set(policy_level(p)), true, now);
	else if (act & POLICY_ACT_BACKLIGHT)
		logged = policy_backlight_result(p, fake_set(policy_level(p)), false, now);
}

static void test_backlight_retry(uint32_t t0) {
	const struct policy_cfg one = {.brightness = 1, .backlight_ms = 30000, .autolock_ms = 0};
	struct policy p;
	uint32_t now = t0;

	hw_level = -1;
	set_fails = 0;
	set_err = -ETIMEDOUT;
	policy_init(&p, &one, now);
	apply_bl(&p, policy_activity(&p, now), now);
	CHECK_INT(hw_level, 1);
	now += 30000;
	apply_bl(&p, policy_tick(&p, now), now);
	CHECK_INT(p.screen, POWERD_SCREEN_DIM);
	CHECK_INT(hw_level, 1);
	now += POLICY_DIM_MS;
	apply_bl(&p, policy_tick(&p, now), now);
	CHECK_INT(p.screen, POWERD_SCREEN_OFF);
	CHECK_INT(hw_level, 0);

	/* The key after "screen off": the write fails (an I2C timeout). */
	set_fails = 1;
	apply_bl(&p, policy_activity(&p, now), now);
	CHECK_INT(p.screen, POWERD_SCREEN_ON);
	CHECK(logged);
	CHECK_INT(hw_level, 0);
	/* More keys on the "lit" screen change nothing in the policy: the retry has to come. */
	CHECK_INT(policy_activity(&p, now + 10), 0);
	CHECK_INT(policy_wait_ms(&p, now + 10), POLICY_BACKLIGHT_RETRY_MS - 10);
	CHECK_INT(policy_tick(&p, now + 50) & POLICY_ACT_BACKLIGHT, 0);
	now += POLICY_BACKLIGHT_RETRY_MS;
	apply_bl(&p, policy_tick(&p, now), now);
	CHECK(!logged);
	CHECK_INT(hw_level, (int)policy_level(&p));
	CHECK_INT(hw_level, 1);
	CHECK_INT(policy_tick(&p, now + 1000) & POLICY_ACT_BACKLIGHT, 0);

	/* A write that never succeeds: the first and POLICY_BACKLIGHT_TRIES more, then quiet. */
	p.screen = POWERD_SCREEN_OFF;
	apply_bl(&p, POLICY_ACT_SCREEN, now);
	set_fails = 100;
	sets = 0;
	apply_bl(&p, policy_activity(&p, now), now);
	for (int i = 0; i < 20; i++) {
		now += POLICY_BACKLIGHT_RETRY_MS;
		apply_bl(&p, policy_tick(&p, now), now);
	}
	CHECK_INT(sets, 1 + POLICY_BACKLIGHT_TRIES);
	CHECK_INT(policy_wait_ms(&p, now) >= POLICY_BACKLIGHT_RETRY_MS, 1);
	/* The next screen change tries again from the start. */
	set_fails = 0;
	now += 30000;
	apply_bl(&p, policy_tick(&p, now), now);
	CHECK_INT(p.screen, POWERD_SCREEN_DIM);
	CHECK_INT(hw_level, 1);

	/* A light that failed for good with the screen on: every key tries once more, until it's lit. */
	set_fails = 100;
	p.screen = POWERD_SCREEN_OFF;
	apply_bl(&p, policy_activity(&p, now), now);
	for (int i = 0; i < 2 * POLICY_BACKLIGHT_TRIES; i++) {
		now += POLICY_BACKLIGHT_RETRY_MS;
		apply_bl(&p, policy_tick(&p, now), now);
	}
	CHECK_INT(p.bl_retry, 0);
	CHECK_INT(policy_activity(&p, now), POLICY_ACT_BACKLIGHT);
	set_fails = 0;
	apply_bl(&p, policy_activity(&p, now), now);
	CHECK_INT(hw_level, policy_level(&p));
	CHECK_INT(policy_activity(&p, now), 0);
	p.screen = POWERD_SCREEN_DIM;

	/* Inhibit stops the timeouts, not the retry. */
	set_fails = 1;
	apply_bl(&p, policy_activity(&p, now), now);
	policy_inhibit(&p, true, now);
	now += POLICY_BACKLIGHT_RETRY_MS;
	CHECK_INT(policy_tick(&p, now) & POLICY_ACT_BACKLIGHT, POLICY_ACT_BACKLIGHT);
	policy_inhibit(&p, false, now);

	/* A refusal that stays (the S75's boost without the W2182, no display): no retry, no log. */
	for (int i = 0; i < 2; i++) {
		set_err = i ? -ENODEV : -EPERM;
		set_fails = 1;
		p.screen = POWERD_SCREEN_OFF;
		apply_bl(&p, policy_activity(&p, now), now);
		CHECK(!logged);
		CHECK_INT(p.bl_retry, 0);
	}
}

/* The level shown while charging (D121), on the E71 tester's charge-only session of
   2026-12-18 (dmesg.old.log 20:56:53-21:22:15, a row every 30 s: uptime s, duty, L mV). The gauge
   held 68 % for the 25 minutes, as the stock's does; the level shown rises from 68 into the high
   90s, never falls, stays below 100 until "full", and the gauge itself is unchanged. */
static int shown_step(struct charge_display *d, struct gauge *g, uint8_t state, int duty, int low) {
	struct display_in in = {.supplied = true,
	        .state = state,
	        .path = POWERD_PATH_PULSED,
	        .duty = duty,
	        .gauge_pct = gauge_percent(g),
	        .l_pct = gauge_shown(gauge_capacity(&prof, low - DISPLAY_LIFT_MV)),
	        .volt_pct = -1};
	return shown_update(d, &in, clock_ms);
}

static int shown_off(struct charge_display *d, struct gauge *g) {
	struct display_in in = {.gauge_pct = gauge_percent(g),
	        .l_pct = -1,
	        .volt_pct = gauge_shown(gauge_capacity(&prof, gauge_mv(g)))};
	return shown_update(d, &in, clock_ms);
}

static void test_charge_display(void) {
	static const struct {
		int up, duty, low;
	} log[] = {{5, 20, 3789}, {35, 95, 4078}, {65, 95, 4126}, {95, 95, 4144}, {125, 95, 4126},
	        {156, 95, 4135}, {186, 95, 4135}, {216, 95, 4141}, {246, 95, 4147}, {276, 95, 4147},
	        {306, 95, 4177}, {337, 95, 4162}, {367, 95, 4159}, {397, 95, 4165}, {428, 95, 4162},
	        {458, 95, 4171}, {488, 95, 4174}, {518, 94, 4204}, {548, 89, 4201}, {578, 87, 4201},
	        {608, 84, 4204}, {638, 83, 4204}, {668, 80, 4201}, {699, 90, 4198}, {729, 72, 4204},
	        {759, 72, 4201}, {789, 70, 4204}, {819, 68, 4201}, {849, 67, 4204}, {879, 64, 4204},
	        {910, 76, 4198}, {941, 52, 4213}, {971, 55, 4198}, {1001, 71, 4198}, {1031, 76, 4177},
	        {1061, 69, 4207}, {1091, 62, 4159}, {1121, 53, 4213}, {1151, 46, 4198},
	        {1182, 46, 4198}, {1212, 46, 4198}, {1242, 46, 4201}, {1272, 59, 4153},
	        {1303, 56, 4195}, {1333, 38, 4198}, {1363, 38, 4198}, {1394, 38, 4201},
	        {1424, 38, 4201}, {1455, 52, 4183}, {1485, 53, 4201}, {1516, 43, 4192}};
	struct gauge g;
	struct charge_display d;
	gauge_init(&g, &prof);
	shown_init(&d);
	clock_ms = 0;
	hold(&g, 3846, false, false, 60000);
	int before = shown_off(&d, &g);
	CHECK_INT(before, gauge_percent(&g));
	add(&g, 3854, true, false);
	int plugin = gauge_percent(&g);
	int shown = shown_step(&d, &g, POWERD_CHARGE_ACTIVE, 20, 3789);
	CHECK_INT(shown, plugin);
	int at10 = -1;
	for (unsigned k = 0; k + 1 < sizeof(log) / sizeof(log[0]); k++)
		for (int t = log[k].up; t < log[k + 1].up; t += 2) {
			add(&g, log[k].low, true, false);
			gauge_charge_tick(&g, 2, false, 2000);
			int now = shown_step(&d, &g, POWERD_CHARGE_ACTIVE, log[k].duty, log[k].low);
			CHECK(now >= shown);
			CHECK(now <= DISPLAY_MAX_PCT);
			shown = now;
			if (at10 < 0 && t >= 600)
				at10 = now;
		}
	CHECK(gauge_percent(&g) > plugin && gauge_percent(&g) <= plugin + 27); /* 1 a minute */
	CHECK(at10 > plugin + 5 && at10 < 95);
	CHECK(shown >= 95);
	printf("charge display: plug-in %d, 10 min %d, 25 min %d (gauge %d)\n", plugin, at10, shown,
	        gauge_percent(&g));
	/* Unplugged at 21:22 with the rested battery at 4150 mV: no level above the voltage's, none
	   above the estimate, none below the gauge. */
	struct charge_display out = d;
	struct gauge go = g;
	for (int i = 0; i < 60; i++) {
		clock_ms += 2000;
		gauge_add(&go, 4150, GAUGE_BATTERY, false, clock_ms);
		int v = shown_off(&out, &go);
		CHECK(v <= shown);
		CHECK(v >= gauge_percent(&go));
		CHECK(v <= gauge_shown(gauge_capacity(&prof, gauge_mv(&go))) || v == gauge_percent(&go));
	}
	/* "Full": 100, as the gauge. */
	gauge_charge_tick(&g, 3, false, CHARGE_TICK_MS);
	CHECK_INT(shown_step(&d, &g, POWERD_CHARGE_FULL, 19, 4222), 100);
	CHECK_INT(gauge_percent(&g), 100);
	/* An inhibited supply (USB): the gauge, no rise. */
	shown_init(&d);
	struct display_in usb = {.gauge_pct = 40, .l_pct = 90, .volt_pct = 45};
	CHECK_INT(shown_update(&d, &usb, 0), 40);
	usb.state = POWERD_CHARGE_ACTIVE;
	CHECK_INT(shown_update(&d, &usb, 600000), 40);
}

/* The automatic diagnostic: more than GAUGE_DIAG_PCT apart either way, once, then again only
   GAUGE_DIAG_MS later, also across a clock wrap. */
static void test_diag(void) {
	struct gauge_diag d = {0};
	uint32_t t = UINT32_MAX - 1000;

	CHECK(!gauge_diag_due(&d, 52, 52 - GAUGE_DIAG_PCT, t));
	CHECK(!gauge_diag_due(&d, 30, 30 + GAUGE_DIAG_PCT, t));
	CHECK(gauge_diag_due(&d, 52, 24, t));
	CHECK(!gauge_diag_due(&d, 52, 24, t + GAUGE_DIAG_MS - 1));
	CHECK(!gauge_diag_due(&d, 52, 50, t + GAUGE_DIAG_MS));
	CHECK(gauge_diag_due(&d, 20, 60, t + GAUGE_DIAG_MS));
	CHECK(!gauge_diag_due(&d, 20, 60, t + GAUGE_DIAG_MS + 1000));
}
/* A fresh start whose first reading is low (the owner's EL71, 2026-12-07: 2729 and 3211 mV
   at two starts, 3600 after a watchdog reset; the readings before and after were 3780-3900):
   the first window's median raises the anchor and the capacity, and no low alert comes from the
   first readings. A battery that is really low still gets its alert once the window is past. */
static void test_start_outlier(void) {
	static const int first[] = {2729, 3211, 3600};
	for (unsigned k = 0; k < sizeof(first) / sizeof(first[0]); k++) {
		struct gauge g;
		struct policy p;
		struct powerd_battery b = {0};
		policy_init(&p, &cfg, 0);
		gauge_init(&g, &prof);
		uint32_t t = 0;
		policy_sample(&p, &g, &b, first[k], POWER_CHARGER_NONE, false, t);
		CHECK(b.alert == POWERD_ALERT_NONE);
		for (int i = 0; i < 30; i++) {
			t += 2000;
			policy_sample(&p, &g, &b, 3800, POWER_CHARGER_NONE, false, t);
			CHECK(b.alert == POWERD_ALERT_NONE);
			CHECK(!p.empty_due);
		}
		CHECK_INT(g.capacity, gauge_capacity(&prof, 3800));
		CHECK(!gauge_seeding(&g));
		printf("start at %d mV, then 3800: capacity %d, percent %d\n", first[k], g.capacity,
		        b.percent);
	}
	/* A low first reading followed by loaded readings below it: the start's sag, learned as
	   before; nothing is raised. */
	struct gauge g;
	gauge_init(&g, &prof);
	clock_ms = 0;
	add(&g, 3861, false, false);
	int cap = g.capacity;
	hold(&g, 3777, false, true, 20000);
	CHECK_INT(g.capacity, cap);
	CHECK(g.offset[1] > 0);
	/* Really low: the alert waits for the window, then comes. */
	struct policy p;
	struct powerd_battery b = {0};
	policy_init(&p, &cfg, 0);
	gauge_init(&g, &prof);
	int low = 3500;
	while (gauge_shown(gauge_capacity(&prof, low)) > POLICY_LOW_PERCENT - 2)
		low -= 10;
	uint32_t t = 0;
	policy_sample(&p, &g, &b, low, POWER_CHARGER_NONE, false, t);
	CHECK(b.alert == POWERD_ALERT_NONE);
	for (int i = 0; i < GAUGE_WINDOW + 1; i++) {
		t += 2000;
		policy_sample(&p, &g, &b, low, POWER_CHARGER_NONE, false, t);
	}
	CHECK(b.alert == POWERD_ALERT_LOW);
}

/* The level shown at a re-plug after a false "full" (the owner's EL71, 2026-12-07 02:57-03:01):
   the gauge held 100, then 98; at the plug its measurement at the voltage + 30 mV gave 70 and the
   level shown stayed at 99. It now starts from the voltage's level before the plug. */
static void test_replug_display(void) {
	struct charge_display d;
	shown_init(&d);
	struct display_in in = {.supplied = true, .state = POWERD_CHARGE_FULL, .gauge_pct = 100};
	CHECK_INT(shown_update(&d, &in, 0), 100);
	in = (struct display_in){.gauge_pct = 99, .volt_pct = 80};
	CHECK_INT(shown_update(&d, &in, 60000), 99); /* the gauge: the floor while unplugged */
	in = (struct display_in){
	        .supplied = true, .state = POWERD_CHARGE_WAIT, .gauge_pct = 80, .l_pct = -1};
	CHECK_INT(shown_update(&d, &in, 120000), 80);
}

/* What the user sees of a charge: the glue of powerd.c around the pure parts. */
struct seen {
	struct gauge g;
	struct charge_display d;
	struct charge_end e;
	struct charge c;
	int shown, state, falls, flips;
};

static void seen_check(struct seen *s, uint8_t state, int duty, const struct amc_cycle *cycle) {
	s->c.state = state;
	s->c.path = state == POWERD_CHARGE_ACTIVE ? POWERD_PATH_PULSED : POWERD_PATH_NONE;
	s->c.duty = duty;
	for (int i = 0; i < 2; i++)
		add(&s->g, cycle->low, true, false);
	clock_ms += CHARGE_TICK_MS - 2 * 2000;
	charge_end_tick(&s->e, &s->c, cycle);
	gauge_charge_end(&s->g, &s->e, &s->c, CHARGE_TICK_MS);
	struct display_in in = {.supplied = true,
	        .state = charge_end_state(&s->e, &s->c),
	        .path = s->c.path,
	        .duty = duty,
	        .ended = charge_end_rounds(&s->e),
	        .rest_pct = s->e.rest_mv ? gauge_shown(gauge_capacity(&prof, s->e.rest_mv)) : -1,
	        .gauge_pct = gauge_percent(&s->g),
	        .l_pct = gauge_shown(gauge_capacity(&prof, cycle->low - DISPLAY_LIFT_MV)),
	        .volt_pct = -1};
	int shown = shown_update(&s->d, &in, clock_ms);
	s->falls += shown < s->shown;
	s->flips += in.state != s->state;
	s->shown = shown;
	s->state = in.state;
}

static struct amc_cycle in_pulses(int low, int high) {
	return (struct amc_cycle){
	        .low = low, .high = high, .pulse_low = low, .n = 150, .in_pulse = 50, .rest_min = 4};
}

static struct amc_cycle at_rest(int low, int high) {
	return (struct amc_cycle){.low = low, .high = high, .pulse_low = -1, .n = 85, .rest_min = 28000};
}

/* Full, the slow cycle's 30 s, waiting, the start and its checks up to the next end. */
static void seen_round(struct seen *s, int rest, int active) {
	struct amc_cycle pulses = in_pulses(4149, 4290), quiet = at_rest(rest, rest + 5);
	for (int i = 0; i < 6; i++)
		seen_check(s, POWERD_CHARGE_FULL, 20, &pulses);
	seen_check(s, POWERD_CHARGE_WAIT, 20, &quiet);
	seen_check(s, POWERD_CHARGE_ACTIVE, 20, &quiet);
	for (int i = 1; i < active; i++)
		seen_check(s, POWERD_CHARGE_ACTIVE, i == 1 ? 40 : 35 - i % 3 * 5, &pulses);
}

static int seen_off(struct seen *s, int mv, int ms) {
	s->c = (struct charge){0};
	s->e = (struct charge_end){0};
	for (int t = 0; t < ms; t += 2000) {
		add(&s->g, mv, false, false);
		s->shown = shown_off(&s->d, &s->g);
	}
	return s->shown;
}

static void seen_start(struct seen *s, int mv) {
	*s = (struct seen){.state = POWERD_CHARGE_ACTIVE};
	gauge_init(&s->g, &prof);
	shown_init(&s->d);
	clock_ms = 0;
	hold(&s->g, mv, false, false, 60000);
	shown_off(&s->d, &s->g);
	s->shown = gauge_percent(&s->g);
}

/* The owner's S75, 2026-12-26 21:47-23:04: the in-pulse limit ended the charge at 3919 mV at rest,
   then once a minute to 3960 mV, and the screen said 100 % and "Charged" throughout. */
static void test_early_end(void) {
	static const struct {
		int from, rest, active; /* s since the first end, the wait's L, checks charging in a round */
	} rounds[] = {{0, 3919, 42}, {240, 3925, 32}, {431, 3930, 10}, {977, 3936, 9}, {1498, 3939, 6},
	        {2135, 3942, 6}, {2716, 3948, 6}, {3352, 3951, 6}, {3923, 3957, 6}, {4500, 3960, 6}};
	const unsigned n = sizeof(rounds) / sizeof(rounds[0]);
	struct seen s;
	seen_start(&s, 3846);
	struct amc_cycle pulses = in_pulses(4100, 4290);
	for (int i = 0; i < 24; i++) /* the last 2 minutes before the first end */
		seen_check(&s, POWERD_CHARGE_ACTIVE, 40, &pulses);
	int before = s.shown, count = 0, first = 0;
	CHECK(before < gauge_shown(gauge_capacity(&prof, 3919)));
	uint32_t start = clock_ms;
	/* The end itself says nothing yet. */
	seen_check(&s, POWERD_CHARGE_FULL, 20, &pulses);
	CHECK_INT(s.shown, before);
	for (unsigned k = 0; k < n; k++) {
		uint32_t until = start + (k + 1 < n ? rounds[k + 1].from : 4596) * 1000u;
		int level = gauge_shown(gauge_capacity(&prof, rounds[k].rest));
		for (; clock_ms < until; count++) {
			seen_round(&s, rounds[k].rest, rounds[k].active);
			CHECK_INT(s.shown, level);
			CHECK(s.g.capacity <= gauge_capacity(&prof, rounds[k].rest));
			if (!first)
				first = s.shown;
		}
	}
	CHECK_INT(s.falls, 0);
	CHECK_INT(s.flips, 0); /* "Charging" throughout */
	CHECK(count > 40);
	int in = s.shown, out = seen_off(&s, 3960, 2000);
	CHECK_INT(out, in);
	out = seen_off(&s, 3960, 10 * 60000);
	CHECK_INT(out, in);
	printf("early end: %d %% before, %d after the first end, %d after %d rounds, %d unplugged\n",
	        before, first, in, count, out);
	CHECK(first >= 79 && first <= 82);
	CHECK(in >= 86 && in <= 88);
}

/* "Full" is full with the resting voltage up there, and stays so through the top-ups; not before
   that reading, and not again after a new plug. */
static void test_real_end(void) {
	struct amc_cycle pulses = in_pulses(4200, 4240), full = at_rest(4160, 4165),
	                 low = at_rest(3990, 3998);
	struct seen s;
	seen_start(&s, 4060);
	for (int i = 0; i < 60; i++)
		seen_check(&s, POWERD_CHARGE_ACTIVE, 30, &pulses);
	for (int i = 0; i < 6; i++) {
		seen_check(&s, POWERD_CHARGE_FULL, 20, &pulses);
		CHECK_INT(s.state, POWERD_CHARGE_ACTIVE);
		CHECK(s.shown <= DISPLAY_MAX_PCT);
	}
	seen_check(&s, POWERD_CHARGE_FULL, 20, &full);
	CHECK_INT(s.state, POWERD_CHARGE_FULL);
	CHECK_INT(s.shown, 100);
	CHECK_INT(s.g.capacity, 100);
	s.flips = 0;
	for (int i = 0; i < 3; i++)
		seen_round(&s, low.low, 6);
	CHECK_INT(s.flips + s.falls, 0);
	CHECK_INT(seen_off(&s, 4150, 2000), 100);

	/* A fault, a pause and no supply are never hidden. */
	for (int state = POWERD_CHARGE_NONE; state <= POWERD_CHARGE_INHIBITED; state++) {
		struct charge c = {.state = (uint8_t)state, .reason = POWERD_CHARGE_TEMPERATURE};
		struct charge_end e = {.full = state % 2, .early = !(state % 2)};
		if (!charge_supplies(c.state, c.reason) || state == POWERD_CHARGE_NONE) {
			CHECK_INT(charge_end_state(&e, &c), state);
			CHECK(!charge_end_tick(&e, &c, &full));
			CHECK(!e.early && !e.full);
		}
	}
	/* Ended from a steady current: the cycle at the end was measured with it on. */
	struct amc a;
	amc_init(&a, AMC_FAST_MS, 0);
	amc_sample(&a, 4201, false, false, 0);
	CHECK_INT(amc_end(&a, AMC_FAST_MS), 1);
	struct charge steady = {.state = POWERD_CHARGE_FULL};
	struct charge_end after = {0};
	CHECK(!charge_end_tick(&after, &steady, &a.last));
	CHECK_INT(charge_end_state(&after, &steady), POWERD_CHARGE_ACTIVE);
	/* A battery plugged in full: at once. */
	struct charge c = {.state = POWERD_CHARGE_FULL};
	struct charge_end e = {0};
	full.rest_min = CHARGE_REST_NONE;
	CHECK(charge_end_tick(&e, &c, &full));
	CHECK_INT(charge_end_state(&e, &c), POWERD_CHARGE_FULL);
	/* Charging on for more than a round's time after an early end: the estimate goes on. */
	e = (struct charge_end){0};
	charge_end_tick(&e, &c, &low);
	c.state = POWERD_CHARGE_ACTIVE;
	for (unsigned i = 0; i + 1 < CHARGE_ROUND_TICKS; i++)
		charge_end_tick(&e, &c, &pulses);
	CHECK(charge_end_rounds(&e));
	charge_end_tick(&e, &c, &pulses);
	CHECK(!charge_end_rounds(&e));
	CHECK_INT(charge_end_state(&e, &c), POWERD_CHARGE_ACTIVE);
}

/* The SGOLD phones: the same rules on their thresholds, whose gauge holds the plug-in level. */
static void test_early_end_sgold(void) {
	struct charge c = {.form = CHARGE_FORM_S66, .state = POWERD_CHARGE_FULL};
	struct charge_end e = {0};
	struct charge_display d;
	shown_init(&d);
	int plug = sgold_percent(3846), shown = plug;
	for (int rest = 3919; rest <= 3999; rest += 5) {
		static const uint8_t states[] = {POWERD_CHARGE_FULL, POWERD_CHARGE_WAIT, POWERD_CHARGE_ACTIVE};
		for (unsigned k = 0; k < sizeof(states); k++) {
			struct amc_cycle cycle = k == 1 ? at_rest(rest, rest + 5) : in_pulses(4180, 4300);
			c.state = states[k];
			charge_end_tick(&e, &c, &cycle);
			struct display_in in = {.supplied = true,
			        .state = charge_end_state(&e, &c),
			        .duty = 20,
			        .ended = charge_end_rounds(&e),
			        .rest_pct = e.rest_mv ? sgold_percent(e.rest_mv) : -1,
			        .gauge_pct = plug,
			        .l_pct = sgold_percent(cycle.low - DISPLAY_LIFT_MV)};
			int now = shown_update(&d, &in, clock_ms += CHARGE_TICK_MS);
			CHECK_INT(in.state, POWERD_CHARGE_ACTIVE);
			CHECK(now >= shown);
			CHECK(now <= sgold_percent(rest));
			shown = now;
		}
		CHECK_INT(shown, sgold_percent(rest));
	}
	struct display_in off = {.gauge_pct = sgold_percent(3999), .volt_pct = sgold_percent(3999)};
	CHECK_INT(shown_update(&d, &off, clock_ms), shown);
}

/* The keypad locked: the screen off after the delay, unless a key comes first (D143). */
static void test_lock_screen_off(void) {
	const struct policy_cfg lock_cfg = {.brightness = 5, .backlight_ms = 30000, .autolock_ms = 0};
	struct policy p;
	policy_init(&p, &lock_cfg, 1000);
	policy_activity(&p, 1000);
	CHECK(policy_screen_off_in(&p, 3000, 2000) == 0);
	CHECK(policy_wait_ms(&p, 2000) == 3000);
	CHECK(policy_tick(&p, 4999) == 0 && p.screen == POWERD_SCREEN_ON);
	CHECK(policy_tick(&p, 5000) == POLICY_ACT_SCREEN && p.screen == POWERD_SCREEN_OFF);
	CHECK(policy_wait_ms(&p, 5000) == UINT32_MAX);
	/* A key lights it for the usual time. */
	CHECK(policy_activity(&p, 6000) == POLICY_ACT_SCREEN);
	CHECK(policy_wait_ms(&p, 6000) == 30000);
	/* A key before the delay is over cancels it. */
	policy_screen_off_in(&p, 3000, 7000);
	policy_activity(&p, 8000);
	CHECK(policy_tick(&p, 10000) == 0 && p.screen == POWERD_SCREEN_ON);
	/* Held on by the test hold; 0 is now; the timeout's own off leaves nothing behind. */
	policy_screen_off_in(&p, 3000, 10000);
	policy_inhibit(&p, true, 10500);
	CHECK(policy_tick(&p, 20000) == 0 && p.screen == POWERD_SCREEN_ON);
	policy_inhibit(&p, false, 20000);
	CHECK(policy_tick(&p, 24000) == 0);
	CHECK(policy_screen_off_in(&p, 0, 24000) == POLICY_ACT_SCREEN);
}

/* updater_run() ends charging, so a charger doesn't make up for a low battery. */
static void test_update_level(void) {
	for (int charging = 0; charging <= 1; charging++) {
		struct powerd_battery b = {.charging = charging};
		CHECK(!policy_update_allowed(&b));
		b.percent = POWERD_UPDATE_PERCENT - 1;
		CHECK(!policy_update_allowed(&b));
		b.percent = POWERD_UPDATE_PERCENT;
		CHECK(policy_update_allowed(&b));
	}
}

/* doc/hw/backlight.md fact 14. */
static void test_light_scale(void) {
	struct power_light_scale s;
	const uint8_t dim[20] = {100, 100, 100, 100, 100, 100, 60, 44, 33, 26, 100, 68, 50, 35, 30};
	uint8_t bad[20] = {5, 0x9C};

	CHECK(power_light_scale_parse(dim, sizeof(dim), &s));
	CHECK(power_light_percent(s.display, 3700) == 100);
	CHECK(power_light_percent(s.keypad, 3400) == 100 && power_light_percent(s.keypad, 3500) == 100);
	CHECK(power_light_percent(s.keypad, 3700) == 80 && power_light_percent(s.keypad, 3900) == 60);
	CHECK(power_light_percent(s.keypad, 5100) == 26 && power_light_percent(s.keypad, 9000) == 26);
	CHECK(!power_light_scale_parse(bad, sizeof(bad), &s) && s.display[0] == 100);
	CHECK(!power_light_scale_parse(dim, 9, &s) && s.keypad[4] == 100);
}

int main(void) {
	power_battery_profile(&prof);
	CHECK(prof.points >= 2);
	CHECK(prof.cutoff_mv > 3000 && prof.cutoff_mv < 3600);
	test_light_scale();
	test_lock_screen_off();
	test_curve();
	test_shown();
	test_filter();
	test_owner_log();
	test_toggles();
	test_fall_rate();
	test_owner_2026_12_12();
	test_owner_2026_12_19();
	test_empty_at_rest();
	test_floor_hold();
	test_empty_estimate();
	test_discharge();
	test_alerts();
	test_charging_rules();
	test_cutoffs();
	test_cutoff_follow();
	test_restart();
	test_plugin_rise();
	test_fault_discharge();
	test_charger_adc_failure();
	test_inhibited_supply();
	test_collapse();
	test_rested();
	test_dip_with_supply();
	test_wait_for_cooling();
	test_update_level();
	test_charge_display();
	test_start_outlier();
	test_diag();
	test_replug_display();
	test_early_end();
	test_real_end();
	test_early_end_sgold();
	test_s68_readings();
	test_timers(1000);
	test_timers(UINT32_MAX - 40000); /* the millisecond clock wraps */
	test_timers(UINT32_MAX - 34900); /* wrap during the fade */
	test_low_repeat(1000);
	test_low_repeat(UINT32_MAX - POLICY_LOW_REPEAT_MS / 2);
	test_backlight_retry(1000);
	test_backlight_retry(UINT32_MAX - 35000);
	test_start();
	return check_result("test_powerd");
}
