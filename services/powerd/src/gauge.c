/* SPDX-License-Identifier: MIT */
/* The battery gauge (core.h; doc/hw/battery.md facts 15-19, 37-44). Pure. */
#include <string.h>

#include "core.h"

int gauge_used(const struct power_battery_profile *p, int mv) {
	const struct power_battery_point *c = p->curve;

	if (mv <= c[0].mv)
		return c[0].used;
	for (unsigned int i = 1; i < p->points; i++) {
		if (mv <= c[i].mv) {
			int dx = c[i].mv - c[i - 1].mv;
			int dy = (int)c[i - 1].used - (int)c[i].used;
			return c[i - 1].used - dy * (mv - c[i - 1].mv) / dx;
		}
	}
	return c[p->points - 1].used;
}

int gauge_capacity(const struct power_battery_profile *p, int mv) {
	int ref = gauge_used(p, p->cutoff_mv);
	if (ref <= 0)
		return 100;
	int part = gauge_used(p, mv) * 100 / ref;
	return part >= 100 ? 0 : 100 - part;
}

int gauge_shown(int capacity) {
	/* Capacity and the shown level in 1/16 %, the stock's table A01D9B74. */
	static const struct {
		int x, y16;
	} map[] = {{0, 0}, {50, 960}, {80, 1440}, {100, 1600}};

	if (capacity <= 0)
		return 0;
	if (capacity >= 100)
		return 100;
	unsigned int i = 1;
	while (capacity > map[i].x)
		i++;
	int y16 = map[i - 1].y16 +
	          (map[i].y16 - map[i - 1].y16) * (capacity - map[i - 1].x) / (map[i].x - map[i - 1].x);
	return y16 / 16;
}

void gauge_init(struct gauge *g, const struct power_battery_profile *p) {
	memset(g, 0, sizeof(*g));
	g->prof = *p;
	gauge_reset(g);
}

static void restart(struct gauge *g) {
	g->n = g->at = 0;
	g->avg = 0;
	g->offset[0] = g->offset[1] = 0;
	g->learning = false;
	g->empty = false;
	g->low = g->floor = false;
}

void gauge_reset(struct gauge *g) {
	restart(g);
	g->capacity = -1;
	g->plugged = false;
	g->saved = 0;
}

static int clamp(int v, int lo, int hi) {
	return v < lo ? lo : v > hi ? hi : v;
}

/* Bits 0-6 the capacity, 7-19 mV, 20 a charger was in, 21 valid. */
#define SAVED_CHARGER (1 << 20)
#define SAVED_VALID   (1 << 21)

int32_t gauge_pack(const struct gauge *g) {
	if (g->capacity < 0 || g->n == 0)
		return 0;
	return g->capacity | clamp(gauge_mv(g), 0, 0x1FFF) << 7 | (g->plugged ? SAVED_CHARGER : 0) |
	       SAVED_VALID;
}

void gauge_restore(struct gauge *g, int32_t packed) {
	g->saved = packed;
}

int gauge_save_step(const struct gauge *g) {
	return g->capacity < 0 ? -1 : (gauge_percent(g) + 9) / 10;
}

/* now, the level of the voltage at the start, or the saved one if that still fits and is lower
   (fact 47). */
static int start_capacity(const struct gauge *g, int now) {
	int cap = g->saved & 0x7F;
	if (!(g->saved & SAVED_VALID) || g->saved >= SAVED_VALID << 1 || cap >= now)
		return now;
	int fell = gauge_capacity(&g->prof, g->saved >> 7 & 0x1FFF) - now;
	if (!(g->saved & SAVED_CHARGER) && (fell > GAUGE_KEEP_FALL || fell < -GAUGE_KEEP_RISE))
		return now;
	return cap;
}

/* The median of the last k readings (the newest at at - 1). */
static int median(const struct gauge *g, unsigned int k) {
	uint16_t v[GAUGE_WINDOW];

	for (unsigned int i = 0; i < k; i++)
		v[i] = g->win[(g->at + 2 * GAUGE_WINDOW - 1 - i) % GAUGE_WINDOW];
	for (unsigned int i = 1; i < k; i++)
		for (unsigned int j = i; j > 0 && v[j - 1] > v[j]; j--) {
			uint16_t t = v[j];
			v[j] = v[j - 1];
			v[j - 1] = t;
		}
	return v[k / 2];
}

static void avg_restart(struct gauge *g, int mv) {
	for (unsigned int i = 0; i < GAUGE_RING; i++)
		g->ring[i] = (uint16_t)mv;
	g->ring_at = 0;
	g->tick_ms = 0;
	g->avg = mv;
}

static void avg_add(struct gauge *g, int mv, uint32_t dt) {
	g->tick_ms += dt;
	if (g->tick_ms < GAUGE_TICK_MS)
		return;
	g->tick_ms = g->tick_ms >= 2 * GAUGE_TICK_MS ? 0 : g->tick_ms - GAUGE_TICK_MS;
	int d = mv - g->avg;
	if (d < 0) {
		d = d < -GAUGE_FALL_MAX_MV ? -GAUGE_FALL_MAX_MV : d;
		if (d < -GAUGE_FALL_KNEE_MV)
			d = -GAUGE_FALL_KNEE_MV + (d + GAUGE_FALL_KNEE_MV) * GAUGE_FALL_PCT / 100;
	} else {
		d = d > GAUGE_RISE_MAX_MV ? GAUGE_RISE_MAX_MV : d;
		if (d > GAUGE_RISE_KNEE_MV)
			d = GAUGE_RISE_KNEE_MV + (d - GAUGE_RISE_KNEE_MV) * GAUGE_RISE_PCT / 100;
	}
	g->ring[g->ring_at] = (uint16_t)clamp(g->avg + d, 0, 0xFFFF);
	g->ring_at = (g->ring_at + 1) % GAUGE_RING;
	int sum = 0;
	for (unsigned int i = 0; i < GAUGE_RING; i++)
		sum += g->ring[i];
	g->avg = sum / GAUGE_RING;
}

/* via_load: ref is an estimate under load (the offset under load is in it). */
static void learn(struct gauge *g, int ref, bool via_load, uint32_t now_ms) {
	g->learning = true;
	g->start = false;
	g->via_load = via_load;
	g->learn_ms = now_ms;
	g->ref = ref;
}

/* GAUGE_RELAX_MS without load: the readings are the rested voltage. A drop the offset without
   load still held is one the battery doesn't have, so the offset under load was that much too
   large too (a drop learned under a heavier load, or discharge learned as load), if the learning
   had it in its reference; the average then restarts at the rested voltage below it: a
   correction of the estimate, not a reading to smooth (as the stock restarts its averages, fact
   38). A step of the rested voltage itself goes through the average. */
static void rested(struct gauge *g) {
	int drop = g->offset[0];

	g->ref -= drop;
	g->offset[0] = 0;
	if (drop <= 0 || !g->via_load)
		return;
	g->offset[1] = clamp(g->offset[1] - drop, 0, GAUGE_SAG_MAX_MV);
	if (g->ref < g->avg)
		avg_restart(g, g->ref);
}

static void learn_end(struct gauge *g) {
	if (!g->loaded)
		rested(g);
	g->offset[0] = 0; /* ended under load: the rest was too short to tell */
	g->learning = g->start = false;
}

static bool held(bool cond, bool *on, uint32_t *since, uint32_t now_ms, uint32_t hold_ms) {
	if (!cond)
		return *on = false;
	if (!*on) {
		*on = true;
		*since = now_ms;
	}
	return now_ms - *since >= hold_ms;
}

static void check_empty(struct gauge *g, bool loaded, uint32_t now_ms) {
	const struct power_battery_profile *p = &g->prof;
	bool rest = !loaded && g->median <= p->cutoff_mv;
	bool est = gauge_mv(g) <= p->cutoff_mv && g->capacity == 0;

	bool low = held(rest || est, &g->low, &g->low_ms, now_ms, GAUGE_EMPTY_HOLD_MS);
	bool floor = held(
	        g->median <= p->cutoff_floor_mv, &g->floor, &g->floor_ms, now_ms, GAUGE_FLOOR_HOLD_MS);
	if (low || floor)
		gauge_set_empty(g);
}

void gauge_set_empty(struct gauge *g) {
	g->empty = true;
	g->capacity = 0; /* fact 20 */
}

static uint32_t measure_period(const struct gauge *g) {
	return g->capacity <= GAUGE_FAST_CAP ? GAUGE_MEASURE_FAST_MS : GAUGE_MEASURE_MS;
}

/* A measurement (facts 17, 41): the capacity at the estimate, only ever lower. */
static void measure(struct gauge *g) {
	g->measure_ms = 0;
	int cap = gauge_capacity(&g->prof, gauge_mv(g));
	if (cap < g->capacity)
		g->capacity = cap;
}

void gauge_add(struct gauge *g, int mv, enum gauge_supply supply, bool loaded, uint32_t now_ms) {
	if (mv < 0)
		mv = 0;
	if (mv > 0xFFFF)
		mv = 0xFFFF;
	bool plugged = supply != GAUGE_BATTERY;
	int before = -1; /* the gauge voltage before a plug, A8D83792 (fact 42) */
	/* A plug, an unplug, and a fault starting or ending with the cable in (the current stops or
	   starts) restart the readings: the voltage jumps. */
	if (g->n > 0 && (plugged != g->plugged ||
	                        (plugged && (supply == GAUGE_FAULT) != (g->supply == GAUGE_FAULT)))) {
		before = gauge_mv(g);
		restart(g);
	}
	g->supply = supply;
	g->last = (uint16_t)mv;
	unsigned int slot = g->at;
	int old = g->n == GAUGE_WINDOW ? g->meds[slot] : -1; /* the median GAUGE_WINDOW readings ago */
	g->win[slot] = (uint16_t)mv;
	g->at = (g->at + 1) % GAUGE_WINDOW;
	bool first = g->n == 0;
	if (g->n < GAUGE_WINDOW)
		g->n++;
	/* Only this load's readings: the other's would add the wrong offset for a few readings. */
	bool change = !first && loaded != g->loaded;
	unsigned int k = change ? 1 : g->steady + 2 < g->n ? g->steady + 2 : g->n;
	int m = median(g, k);
	g->median = (uint16_t)m;
	g->meds[slot] = (uint16_t)m;

	if (g->seeding && !first && !plugged && !g->plugged) {
		/* A fresh start's first GAUGE_WINDOW readings without a supply. The first reading is the
		   rested anchor and later ones sag below it (the start's learning, below); a median above
		   the anchor means the first reading was low (2729 or 3211 mV on the owner's EL71), so
		   the anchor, the estimate and the capacity rise to it. Never lowered here. */
		if (m > g->ref) {
			g->ref = m;
			avg_restart(g, m);
			int cap = start_capacity(g, gauge_capacity(&g->prof, m));
			if (cap > g->capacity)
				g->capacity = cap;
		}
		g->seeding = g->n < GAUGE_WINDOW;
	} else if (!first) {
		g->seeding = false;
	}
	if (first) {
		g->loaded = loaded;
		avg_restart(g, m);
		g->ref = m;
		g->offset[0] = g->offset[1] = 0;
		g->learning = g->start = true;
		g->via_load = false;
		g->learn_ms = g->change_ms = g->last_ms = now_ms;
		g->steady = 0;
		g->measure_ms = 0;
		if (g->capacity < 0) {
			g->capacity = start_capacity(g, gauge_capacity(&g->prof, m));
			g->seeding = !plugged;
		}
		if (plugged && !g->plugged) {
			/* Charger in (fact 42): at least 7, a measurement at the voltage + 30 mV. */
			int cap = g->capacity < GAUGE_PLUG_MIN_CAP ? GAUGE_PLUG_MIN_CAP : g->capacity;
			int meas = gauge_capacity(&g->prof, (before > 0 ? before : m) + GAUGE_PLUG_MV);
			g->capacity = meas < cap ? meas : cap;
			g->plugin = g->capacity;
			g->rise_ms = g->rises = 0;
			g->status = 2;
		} else if (!plugged && g->plugged) {
			g->status = 2; /* charger out (fact 44): the capacity is kept */
		}
		g->plugged = plugged;
		if (supply != GAUGE_SUPPLIED)
			check_empty(g, loaded, now_ms);
		return;
	}

	uint32_t dt = now_ms - g->last_ms;
	g->last_ms = now_ms;
	if (g->learning && now_ms - g->learn_ms >= GAUGE_LEARN_MS &&
	        (g->loaded || now_ms - g->change_ms >= GAUGE_RELAX_MS))
		learn_end(g);
	if (loaded != g->loaded) {
		bool settled = now_ms - g->change_ms >= GAUGE_LEARN_MS;

		if (loaded && now_ms - g->change_ms >= GAUGE_RELAX_MS)
			rested(g);
		g->loaded = loaded;
		g->change_ms = now_ms;
		g->steady = 0;
		if (settled && !g->learning)
			learn(g, gauge_mv(g), !loaded, now_ms);
	} else if (g->steady < 2 * GAUGE_WINDOW) {
		g->steady++;
	}

	int est = m;
	if (supply == GAUGE_BATTERY) {
		int *off = &g->offset[loaded];

		/* A step within one load (old's window all of this load): learned like a change of load,
		   held at the estimate before it. */
		if (!g->learning && g->steady >= 2 * GAUGE_WINDOW && old >= 0 &&
		        (m - old >= GAUGE_STEP_MV || old - m >= GAUGE_STEP_MV))
			learn(g, old + *off, loaded, now_ms);
		if (g->learning) {
			*off = clamp(g->ref - m, loaded ? 0 : -GAUGE_SAG_MAX_MV, GAUGE_SAG_MAX_MV);
			g->via_load |= loaded;
		}
		est = m + *off;
	}
	avg_add(g, est, dt);

	if (plugged) {
		if (supply == GAUGE_FAULT)
			check_empty(g, loaded, now_ms);
		return;
	}
	if (gauge_empty(g)) {
		g->capacity = 0;
		return;
	}
	g->measure_ms += dt;
	if (g->measure_ms >= measure_period(g))
		measure(g);
	check_empty(g, loaded, now_ms);
}

static void plugin_rise(struct gauge *g, bool near, uint32_t dt_ms) {
	g->rise_ms += dt_ms;
	if (g->rise_ms >= GAUGE_PLUG_RISE_MS) {
		g->rise_ms -= GAUGE_PLUG_RISE_MS;
		if (g->rises < GAUGE_PLUG_RISES && g->plugin < GAUGE_PLUG_KEEP_CAP) {
			g->rises++;
			g->plugin++;
		}
	}
	if (near)
		g->plugin = g->capacity > GAUGE_PLUG_NEAR_CAP ? g->capacity : GAUGE_PLUG_NEAR_CAP;
}

void gauge_charge_tick(struct gauge *g, unsigned status, bool near, uint32_t dt_ms) {
	if (!g->plugged || g->capacity < 0 || g->n == 0)
		return;
	unsigned prev = g->status;
	if ((status == 3 && prev < 3) || (status == 2 && prev == 3))
		g->capacity = 100;
	else if (status == 2 && (prev == 4 || prev == 5))
		avg_restart(g, g->median); /* the averages restart */
	if (status == 2 && prev >= 3)
		g->plugin = g->capacity;
	if (status == 2)
		plugin_rise(g, near, dt_ms);
	if (status == 2 && g->capacity < GAUGE_PLUG_KEEP_CAP)
		g->capacity = g->plugin;
	g->status = (uint8_t)status;
	g->measure_ms += dt_ms;
	if (status == 3 || g->measure_ms < measure_period(g))
		return;
	measure(g);
}

int gauge_mv(const struct gauge *g) {
	return g->avg;
}

int gauge_percent(const struct gauge *g) {
	return g->capacity < 0 ? 0 : gauge_shown(g->capacity);
}

bool gauge_seeding(const struct gauge *g) {
	return g->capacity < 0 || g->seeding;
}

bool gauge_empty(const struct gauge *g) {
	return g->empty;
}

bool gauge_diag_due(struct gauge_diag *d, int shown, int volt, uint32_t now_ms) {
	if (shown - volt <= GAUGE_DIAG_PCT && volt - shown <= GAUGE_DIAG_PCT)
		return false;
	if (d->said && now_ms - d->at < GAUGE_DIAG_MS)
		return false;
	d->said = true;
	d->at = now_ms;
	return true;
}
