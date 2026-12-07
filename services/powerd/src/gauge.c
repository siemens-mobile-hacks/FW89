/* SPDX-License-Identifier: MIT */
/* The battery gauge (core.h; doc/hw/battery.md facts 15-19). Pure. */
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

void gauge_reset(struct gauge *g) {
	g->n = g->at = 0;
	g->avg16 = 0;
	g->capacity = -1;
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

void gauge_add(struct gauge *g, int mv, bool charging) {
	if (mv < 0)
		mv = 0;
	if (mv > 0xFFFF)
		mv = 0xFFFF;
	if (g->n > 0 && charging != g->charging)
		gauge_reset(g);
	g->charging = charging;
	g->last = (uint16_t)mv;
	g->win[g->at] = (uint16_t)mv;
	g->at = (g->at + 1) % GAUGE_WINDOW;
	bool first = g->n == 0;
	if (g->n < GAUGE_WINDOW)
		g->n++;

	int m16 = median(g) * 16;
	g->avg16 = first ? m16 : g->avg16 + (m16 - g->avg16) / 4;

	int cap = gauge_capacity(&g->prof, gauge_mv(g));
	if (!charging && g->capacity >= 0 && cap > g->capacity)
		cap = g->capacity;
	g->capacity = cap;
}

int gauge_mv(const struct gauge *g) {
	return (int)((g->avg16 + 8) / 16);
}

int gauge_percent(const struct gauge *g) {
	return g->capacity < 0 ? 0 : gauge_shown(g->capacity);
}

bool gauge_empty(const struct gauge *g) {
	return g->n > 0 && gauge_mv(g) <= g->prof.cutoff_mv;
}
