/* SPDX-License-Identifier: MIT */
/*
 * hal/charge_tick.h on the host: the tick, its sampled slots and the pulsed path's edges follow
 * hal/src/pmic/pmic_charge_tick.c, with fake_charge_tick() in place of the GPTU1 interrupt.
 * PM_CHARGE_UC goes through hal_pmic_charge_uc_high/low, which the test fakes.
 */
#include <stdint.h>

#include <hal/charge_tick.h>
#include <hal/pmic.h>

#include "fake_charge_tick.h"

static bool running;
static uint32_t ticks;
static unsigned int pending; /* sampled ticks hal_charge_tick_wait() hasn't taken */

static struct {
	bool on;
	bool level;
	unsigned int on_ticks, off_ticks;
	uint32_t left;
	uint32_t off_at;
	bool off_seen;
} pulse;

static struct {
	bool on;
	unsigned int lap, slot;
	uint32_t mask[(HAL_CHARGE_LAP_MAX + 31) / 32];
} smp;

static void level(bool high) {
	if (pulse.level && !high) {
		pulse.off_at = ticks;
		pulse.off_seen = true;
	}
	pulse.level = high;
	if (high)
		hal_pmic_charge_uc_high();
	else
		hal_pmic_charge_uc_low();
}

void fake_charge_tick(unsigned int n) {
	while (running && n--) {
		++ticks;
		if (smp.on && smp.lap) {
			unsigned int k = smp.slot;
			smp.slot = k + 1 == smp.lap ? 0 : k + 1;
			if (smp.mask[k / 32] & (1u << (k % 32)))
				pending++;
		}
		if (pulse.on && --pulse.left == 0) {
			if (pulse.level && pulse.off_ticks) {
				level(false);
				pulse.left = pulse.off_ticks;
			} else {
				level(true);
				pulse.left = pulse.on_ticks;
			}
		}
	}
}

bool fake_charge_tick_running(void) {
	return running;
}

int hal_charge_tick_start(void) {
	if (!running) {
		ticks = 0;
		smp.slot = 0;
		pending = 0;
		running = true;
	}
	return 0;
}

void hal_charge_tick_stop(void) {
	pulse.on = false;
	smp.on = false;
	running = false;
}

bool hal_charge_tick_wait(uint32_t *tick, uint32_t timeout_ms) {
	(void)timeout_ms;
	if (tick)
		*tick = ticks;
	if (!running || pending == 0)
		return false;
	pending--;
	return true;
}

void hal_charge_tick_sampling(const uint32_t *mask, unsigned int lap, bool on) {
	if (lap > HAL_CHARGE_LAP_MAX)
		lap = HAL_CHARGE_LAP_MAX;
	if (mask && lap != smp.lap) {
		smp.lap = lap;
		smp.slot = 0;
		for (unsigned int i = 0; i < sizeof(smp.mask) / sizeof(smp.mask[0]); i++)
			smp.mask[i] = i * 32 < lap ? mask[i] : 0;
	}
	smp.on = on && smp.lap;
}

void hal_charge_pulse(unsigned int on, unsigned int off) {
	if (on == 0 || !running) {
		pulse.on = false;
		level(false);
	} else if (!pulse.on || on != pulse.on_ticks) {
		pulse.on = true;
		pulse.on_ticks = on;
		pulse.off_ticks = off;
		pulse.left = on;
		pulse.off_seen = false;
		level(true);
	} else {
		pulse.off_ticks = off;
	}
}

void hal_charge_pulse_stop(bool high) {
	pulse.on = false;
	level(high);
}

void hal_charge_pulse_state(struct hal_charge_pulse_state *out) {
	out->running = pulse.on;
	out->level = pulse.level;
	out->since_off = pulse.off_seen ? ticks - pulse.off_at : UINT32_MAX;
}
