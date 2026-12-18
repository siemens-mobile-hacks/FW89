/* SPDX-License-Identifier: MIT */
/* The battery gauge (core.h; doc/hw/battery.md facts 15-19, 40-44). Pure. */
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
	g->capm = 0;
	g->plugged = false;
}

static int median(const struct gauge *g) {
	uint16_t v[GAUGE_WINDOW];

	memcpy(v, g->win, g->n * sizeof(v[0]));
	for (unsigned int i = 1; i < g->n; i++)
		for (unsigned int j = i; j > 0 && v[j - 1] > v[j]; j--) {
			uint16_t t = v[j];
			v[j] = v[j - 1];
			v[j - 1] = t;
		}
	return v[g->n / 2];
}

static int clamp(int v, int lo, int hi) {
	return v < lo ? lo : v > hi ? hi : v;
}

static void set_capacity(struct gauge *g, int cap) {
	g->capacity = cap;
	g->capm = cap * 1000;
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
	if (low || floor) {
		g->empty = true;
		set_capacity(g, 0); /* fact 20 */
	}
}

void gauge_add(struct gauge *g, int mv, enum gauge_supply supply, bool loaded, uint32_t now_ms) {
	if (mv < 0)
		mv = 0;
	if (mv > 0xFFFF)
		mv = 0xFFFF;
	bool plugged = supply != GAUGE_BATTERY;
	int before = -1; /* the gauge voltage before a plug, A8D83792 (fact 42) */
	if (g->n > 0 && plugged != g->plugged) {
		before = gauge_mv(g);
		restart(g);
	}
	g->supply = supply;
	g->last = (uint16_t)mv;
	g->win[g->at] = (uint16_t)mv;
	g->at = (g->at + 1) % GAUGE_WINDOW;
	bool first = g->n == 0;
	if (g->n < GAUGE_WINDOW)
		g->n++;
	int m = median(g);
	g->median = (uint16_t)m;

	if (g->seeding && !first && !plugged && !g->plugged) {
		/* A fresh start's first GAUGE_WINDOW readings without a supply. The first reading is the
		   rested anchor and later ones sag below it (the start's learning, below); a median above
		   the anchor means the first reading was low (2729 or 3211 mV on the owner's EL71), so
		   the anchor, the estimate and the capacity rise to it. Never lowered here. */
		if (m > g->ref) {
			g->ref = m;
			g->avg = m * GAUGE_SCALE;
			int cap = gauge_capacity(&g->prof, m);
			if (cap > g->capacity)
				set_capacity(g, cap);
		}
		g->seeding = g->n < GAUGE_WINDOW;
	} else if (!first) {
		g->seeding = false;
	}
	if (first) {
		g->loaded = loaded;
		g->avg = m * GAUGE_SCALE;
		g->ref = m;
		g->offset[0] = g->offset[1] = 0;
		g->learning = g->start = true;
		g->learn_ms = g->change_ms = g->last_ms = now_ms;
		if (g->capacity < 0) {
			set_capacity(g, gauge_capacity(&g->prof, m));
			g->seeding = !plugged;
		}
		if (plugged && !g->plugged) {
			/* Charger in (fact 42): at least 7, a measurement at the voltage + 30 mV. */
			int cap = g->capacity < GAUGE_PLUG_MIN_CAP ? GAUGE_PLUG_MIN_CAP : g->capacity;
			int meas = gauge_capacity(&g->prof, (before > 0 ? before : m) + GAUGE_PLUG_MV);
			set_capacity(g, meas < cap ? meas : cap);
			g->plugin = g->capacity;
			g->status = 2;
			g->measure_ms = 0;
		} else if (!plugged && g->plugged) {
			g->status = 2; /* charger out (fact 44): the capacity is kept */
		}
		g->plugged = plugged;
		if (supply != GAUGE_SUPPLIED)
			check_empty(g, loaded, now_ms);
		return;
	}

	uint32_t dt = now_ms - g->last_ms;
	if (dt > GAUGE_DT_MAX_MS)
		dt = GAUGE_DT_MAX_MS;
	g->last_ms = now_ms;
	if (g->learning && now_ms - g->learn_ms >= GAUGE_LEARN_MS)
		g->learning = false;
	if (loaded != g->loaded) {
		bool settled = now_ms - g->change_ms >= GAUGE_LEARN_MS;

		g->loaded = loaded;
		g->change_ms = now_ms;
		if (settled && !g->learning) {
			g->learning = true;
			g->start = false;
			g->learn_ms = now_ms;
			g->ref = gauge_mv(g);
			g->offset[loaded] = loaded ? 0 : GAUGE_SAG_MAX_MV;
		}
	}

	int est = m;
	if (supply == GAUGE_BATTERY) {
		int *off = &g->offset[loaded];

		if (g->learning) {
			int d = clamp(g->ref - m, loaded || g->start ? 0 : -GAUGE_SAG_MAX_MV, GAUGE_SAG_MAX_MV);
			/* Under load (and at the start) the largest drop; without it the smallest, as the
			 * battery recovers. */
			if (loaded || g->start ? d > *off : d < *off)
				*off = d;
		}
		est = m + *off;
	}
	g->avg += (int32_t)(((int64_t)est * GAUGE_SCALE - g->avg) * dt / (GAUGE_TAU_MS + dt));

	if (plugged) {
		if (supply == GAUGE_FAULT)
			check_empty(g, loaded, now_ms);
		return;
	}
	int cap = gauge_capacity(&g->prof, gauge_mv(g));
	if (gauge_empty(g)) {
		set_capacity(g, 0);
		return;
	}
	if (cap < g->capacity) {
		int32_t floor = cap * 1000;
		int32_t step = (int32_t)(dt * GAUGE_FALL_PER_MIN * 1000u / 60000u);
		g->capm = g->capm - step > floor ? g->capm - step : floor;
		g->capacity = (g->capm + 999) / 1000;
	}
	check_empty(g, loaded, now_ms);
}

void gauge_charge_tick(struct gauge *g, unsigned status, uint32_t dt_ms) {
	if (!g->plugged || g->capacity < 0 || g->n == 0)
		return;
	unsigned prev = g->status;
	if ((status == 3 && prev < 3) || (status == 2 && prev == 3))
		set_capacity(g, 100);
	else if (status == 2 && (prev == 4 || prev == 5))
		g->avg = g->median * GAUGE_SCALE; /* the averages restart */
	if (status == 2 && g->capacity < GAUGE_PLUG_KEEP_CAP)
		set_capacity(g, g->plugin);
	g->status = (uint8_t)status;
	g->measure_ms += dt_ms;
	uint32_t period = g->capacity <= GAUGE_FAST_CAP ? GAUGE_MEASURE_FAST_MS : GAUGE_MEASURE_MS;
	if (status == 3 || g->measure_ms < period)
		return;
	g->measure_ms = 0;
	int cap = gauge_capacity(&g->prof, gauge_mv(g));
	if (cap < g->capacity)
		set_capacity(g, cap);
}

int gauge_mv(const struct gauge *g) {
	return (int)((g->avg + GAUGE_SCALE / 2) / GAUGE_SCALE);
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
