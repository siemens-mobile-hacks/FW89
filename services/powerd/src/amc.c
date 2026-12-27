/* SPDX-License-Identifier: MIT */
/* The AMC cycle (core.h; doc/hw/charging.md facts 54, 69-75; D107). Pure. */
#include "core.h"

static void clear(struct amc_cycle *c) {
	*c = (struct amc_cycle){.low = -1,
	        .high = -1,
	        .pulse_low = -1,
	        .rest_min = CHARGE_REST_NONE,
	        .low_rest = CHARGE_REST_NONE};
}

void amc_init(struct amc *a, uint32_t period_ms, uint32_t now_ms) {
	*a = (struct amc){.start_ms = now_ms, .period_ms = period_ms, .peak = -1, .high = -1};
	clear(&a->cur);
	clear(&a->last);
}

/* A new rate starts a new cycle: samples from before (in a pulse, when charging stopped) don't
   reach the first slow cycle's H. */
void amc_rate(struct amc *a, uint32_t period_ms) {
	if (period_ms != a->period_ms)
		clear(&a->cur);
	a->period_ms = period_ms;
}

bool amc_battery_slot(unsigned slot) {
	return slot == 0 || (slot >= 4 && slot <= 6) || (slot >= 17 && slot <= 56);
}

void amc_mask(uint32_t mask[(AMC_LAP + 31) / 32]) {
	for (unsigned i = 0; i < (AMC_LAP + 31) / 32; i++)
		mask[i] = 0;
	for (unsigned k = 0; k < AMC_LAP; k++)
		if (amc_battery_slot(k))
			mask[k / 32] |= 1u << (k % 32);
}

bool amc_sampling(const struct amc *a, uint32_t now_ms) {
	return a->period_ms <= AMC_FAST_MS || now_ms - a->start_ms + AMC_LAP_MS >= a->period_ms;
}

void amc_sample(struct amc *a, int mv, bool pulse, bool burst, uint32_t rest_ms) {
	struct amc_cycle *c = &a->cur;
	if (mv <= 0)
		return;
	if (mv > c->high)
		c->high = mv;
	if (burst) {
		c->bursts++;
		return;
	}
	c->n++;
	if (pulse) {
		c->in_pulse++;
		if (c->pulse_low < 0 || mv < c->pulse_low)
			c->pulse_low = mv;
	} else if (rest_ms < c->rest_min)
		c->rest_min = rest_ms;
	if (c->low < 0 || mv < c->low) {
		c->low = mv;
		c->low_rest = pulse ? 0 : rest_ms;
	}
}

int amc_end(struct amc *a, uint32_t now_ms) {
	if (now_ms - a->start_ms < a->period_ms)
		return -1;
	a->start_ms = now_ms;
	bool had = a->cur.n > 0;
	if (had)
		a->last = a->cur;
	if (a->cur.high > a->peak)
		a->peak = a->cur.high;
	clear(&a->cur);
	return had;
}

static uint8_t pace(uint32_t period_ms) {
	return period_ms <= AMC_FAST_MS ? AMC_MISSES - 1 : 0;
}

void amc_health_init(struct amc_health *h, uint32_t period_ms, uint32_t now_ms) {
	*h = (struct amc_health){.period_ms = period_ms,
	        .heard_ms = now_ms,
	        .q = CHARGE_Q_MAX,
	        .pace = pace(period_ms)};
}

unsigned amc_health(struct amc_health *h, uint32_t period_ms, uint32_t now_ms) {
	if (period_ms != h->period_ms) { /* amc_set_cycle starts anew too */
		h->period_ms = period_ms;
		h->heard_ms = now_ms;
		h->pace = pace(period_ms);
	}
	/* Half a cycle late isn't missed yet: a cycle ends with the sampler's first pass after it. */
	int32_t late = (int32_t)(period_ms + period_ms / 2);
	for (; (int32_t)(now_ms - h->heard_ms) >= late; h->heard_ms += period_ms) {
		if (h->pace > 0) {
			h->pace--;
			continue;
		}
		h->pace = pace(period_ms);
		if (h->q > 0)
			h->q--;
	}
	return h->q;
}

void amc_health_cycle(struct amc_health *h, uint32_t now_ms) {
	h->cycles++;
	h->heard_ms = now_ms;
	h->pace = pace(h->period_ms);
	if (h->q < CHARGE_Q_MAX)
		h->q++;
}

int amc_take_high(struct amc *a) {
	if (a->peak > AMC_HIGH_MIN_MV)
		a->high = a->peak;
	a->peak = -1;
	return a->high;
}
