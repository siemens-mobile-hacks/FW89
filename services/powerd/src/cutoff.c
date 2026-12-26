/* SPDX-License-Identifier: MIT */
/* The adaptive cut-offs (core.h; doc/hw/battery.md facts 48-51). Pure. */
#include "core.h"

/* The supply a burst at full power must leave. */
#define BURST_MIN_MV 3110
/* A smaller drop is within the readings' noise. */
#define DROP_MIN 15
#define LEVELS   6u

/* How far the idle voltage is above the loaded one, by temperature and loaded cut-off (fact 50). */
static const int16_t rest_dk[] = {2630, 2730, 2830, 2930, 3030};
static const int16_t rest_mv[] = {3300, 3400, 3500, 3700};
static const int16_t rest_up[5][4] = {
        {368, 334, 296, 267},
        {253, 214, 195, 149},
        {187, 136, 121, 103},
        {116, 101, 83, 80},
        {82, 76, 54, 68},
};

/* The index of the lower neighbour in v[n] and the way to the next in *part of *span. */
static unsigned int between(const int16_t *v, unsigned int n, int x, int *part, int *span) {
	unsigned int i = 0;
	while (i < n - 2u && x >= v[i + 1u])
		i++;
	*span = v[i + 1u] - v[i];
	*part = x < v[i] ? 0 : x > v[i + 1u] ? *span : x - v[i];
	return i;
}

static int rest(int dk, int loaded) {
	int tp, ts, mp, ms;
	unsigned int t = between(rest_dk, 5, dk, &tp, &ts), m = between(rest_mv, 4, loaded, &mp, &ms);
	int cold = rest_up[t][m] * (ms - mp) + rest_up[t][m + 1u] * mp;
	int warm = rest_up[t + 1u][m] * (ms - mp) + rest_up[t + 1u][m + 1u] * mp;
	return (cold * (ts - tp) + warm * tp) / (ms * ts);
}

struct power_battery_cutoffs cutoff_start(
        const struct power_battery_profile *p, struct power_battery_cutoffs c) {
	const struct power_battery_adapt *a = &p->adapt;

	if (c.loaded < p->cutoff_floor_mv || c.loaded > a->loaded_max_mv || c.idle < a->idle_min_mv ||
	        c.idle > a->idle_max_mv)
		return (struct power_battery_cutoffs){p->cutoff_mv, a->loaded_mv};
	return c;
}

struct power_battery_cutoffs cutoff_learn(const struct power_battery_profile *p,
        struct power_battery_cutoffs now, int drop, unsigned int band, unsigned int pcl, int dk) {
	const struct power_battery_adapt *a = &p->adapt;

	if (!a->loaded_mv || band > 3)
		return now;
	bool low_band = band == 0 || band == 3;
	unsigned int row = low_band ? 0 : band;
	/* Level 5 is the highest of 900 and 850, 0 (and 1900's 30 and 31) of the others; 2 dB a level. */
	unsigned int k = low_band ? (pcl > 5 ? pcl - 5 : 0) : pcl >= 29 ? 0 : pcl;

	int loaded = now.loaded;
	if (k < LEVELS && drop >= DROP_MIN && drop < a->drop_max[row])
		loaded = BURST_MIN_MV + drop * a->drop[row][0] / a->drop[row][k];
	if (loaded < BURST_MIN_MV + a->drop_low[row])
		loaded = (7 * now.loaded + loaded) / 8;
	if (loaded < p->cutoff_floor_mv)
		loaded = p->cutoff_floor_mv;
	if (loaded > a->loaded_max_mv)
		loaded = a->loaded_mv;
	int idle = loaded + rest(dk, loaded);
	if (idle < a->idle_min_mv || idle > a->idle_max_mv)
		idle = p->cutoff_mv;
	return (struct power_battery_cutoffs){(uint16_t)idle, (uint16_t)loaded};
}

int32_t cutoff_pack(struct power_battery_cutoffs c) {
	return c.idle | c.loaded << 13;
}

struct power_battery_cutoffs cutoff_unpack(int32_t v) {
	return (struct power_battery_cutoffs){v & 0x1FFF, v >> 13 & 0x1FFF};
}
