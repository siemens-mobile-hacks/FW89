/* SPDX-License-Identifier: MIT */
/*
 * The charging state machine (doc/powerd.md, "Charging supervision"): the stock EL71v45's
 * (doc/hw/charging.md facts 28-48), with FW89's stricter fault handling on top (D98). Pure.
 */
#include <stdbool.h>
#include <stdint.h>

#include "core.h"

/* The board temperature correction added to the readings (fact 32): mV per 0.1 K, times 10. */
#define CORR_COLD_DK  2930
#define CORR_HOT_DK   3130
#define CORR_COLD_X10 2
#define CORR_HOT_X10  5
/* The battery correction that lowers the pulsed path's target (fact 33). */
#define BCORR_COLD_DK 2830
#define BCORR_HOT_DK  3130
#define BCORR_X10     5

void charge_init(struct charge *c) {
	*c = (struct charge){.state = POWERD_CHARGE_NONE,
	        .low = -1,
	        .last_high = -1,
	        .last_low = -1,
	        .last_dk = -1,
	        .rest_min = CHARGE_REST_NONE,
	        .step = {.rest_min = CHARGE_REST_NONE}};
}

static bool set(struct charge *c, uint8_t state, uint8_t reason) {
	bool changed = c->state != state || c->reason != reason;
	c->state = state;
	c->reason = reason;
	return changed;
}

bool charge_present(struct charge *c, int charger, bool allowed) {
	bool present = charger == POWER_CHARGER_CHARGER || charger == POWER_CHARGER_USB;
	bool supported = allowed && charger == POWER_CHARGER_CHARGER;
	if (present == c->present && supported == c->supported)
		return false;
	charge_init(c);
	c->present = present;
	c->supported = supported;
	if (present && supported)
		c->state = POWERD_CHARGE_WAIT;
	else if (present)
		set(c, POWERD_CHARGE_INHIBITED, POWERD_CHARGE_UNSUPPORTED);
	return true;
}

void charge_reading(struct charge *c, int mv, uint32_t rest_ms) {
	if (mv <= 0)
		return;
	c->samples++;
	if (c->request != 0)
		c->in_pulse++;
	else if (rest_ms < c->rest_min)
		c->rest_min = rest_ms;
	if (c->low < 0 || mv < c->low) {
		c->low = mv;
		c->low_rest = c->request != 0 ? 0 : rest_ms;
	}
	if (mv > c->high)
		c->high = mv;
}

void charge_peak(struct charge *c, int mv) {
	if (mv > c->high)
		c->high = mv;
}

unsigned charge_q(unsigned q, bool ok) {
	if (ok)
		return q < CHARGE_Q_MAX ? q + 1 : CHARGE_Q_MAX;
	return q > 0 ? q - 1 : 0;
}

static void stop(struct charge *c) {
	c->current = 0;
	c->request = 0;
}

bool charge_fault(struct charge *c, uint8_t reason) {
	if (c->state == POWERD_CHARGE_FAULT)
		return false;
	stop(c);
	c->path = POWERD_PATH_NONE;
	return set(c, POWERD_CHARGE_FAULT, reason);
}

bool charge_events(struct charge *c, uint32_t events) {
	if (!c->present)
		return false;
	if (events & POWER_CHARGER_EVT_OVERVOLTAGE)
		return charge_fault(c, POWERD_CHARGE_PMIC_OVERVOLTAGE);
	if (events & POWER_CHARGER_EVT_SHORT)
		return charge_fault(c, POWERD_CHARGE_SHORT);
	if (events & POWER_CHARGER_EVT_UNEXPECTED)
		return charge_fault(c, POWERD_CHARGE_UNEXPECTED);
	return false;
}

static int correction(int dk) {
	int x10 = 0;
	if (dk < CORR_COLD_DK)
		x10 = CORR_COLD_X10 * (CORR_COLD_DK - dk);
	else if (dk > CORR_HOT_DK)
		x10 = CORR_HOT_X10 * (dk - CORR_HOT_DK);
	return x10 / 10;
}

static int battery_correction(int tb) {
	if (tb < BCORR_COLD_DK)
		return BCORR_X10 * (BCORR_COLD_DK - tb) / 10;
	if (tb > BCORR_HOT_DK)
		return BCORR_X10 * (tb - BCORR_HOT_DK) / 10;
	return 0;
}

/* The battery's window with the hysteresis of the last check, and "system OK" (facts 32, 33). */
static bool temperature_ok(struct charge *c, const struct charge_in *in) {
	int tb = in->dk - CHARGE_TB_OFFSET_DK;
	int h = c->hyst ? CHARGE_TB_HYST_DK : 0;
	bool battery = tb > CHARGE_TB_MIN_DK + h && tb + h < CHARGE_TB_MAX_DK;
	c->hyst = !battery;
	return battery && in->dk <= CHARGE_BOARD_MAX_DK && in->q >= CHARGE_Q_MIN;
}

/* Fact 37: stepped when the board correction is non-zero (class 1's +0x14 and the row's +0x60
   are 0), pulsed when the layer-1 state isn't 0x10 (class 1 and the row allow it), else on/off. */
static uint8_t choose_path(const struct charge_in *in) {
	if (correction(in->dk) != 0)
		return POWERD_PATH_STEPPED;
	return in->busy ? POWERD_PATH_ONOFF : POWERD_PATH_PULSED;
}

static void enter_path(struct charge *c, uint8_t path) {
	c->path = path;
	c->ceiling = path == POWERD_PATH_STEPPED ? CHARGE_WALL_MA : CHARGE_NO_LIMIT;
	if (c->current > c->ceiling)
		c->current = c->ceiling;
}

static void start(struct charge *c, const struct charge_in *in, int low, uint32_t now) {
	c->ticks = 0;
	c->deadline = CHARGE_DEADLINE_TICKS;
	c->current = 0;
	enter_path(c, choose_path(in));
	bool weak = low < CHARGE_LOW_START_MV;
	c->current = weak ? c->ceiling : 0;
	c->duty = weak ? CHARGE_DUTY_LOW : CHARGE_DUTY_START;
	c->pulse_t0 = now;
}

/* One step of the regulator (facts 37, 38). Returns true when it is complete (full). */
static bool regulate(struct charge *c, const struct charge_in *in, int high, int low) {
	uint8_t path = choose_path(in);
	if (path != c->path)
		enter_path(c, path);
	switch (c->path) {
		case POWERD_PATH_STEPPED:
			if (low < CHARGE_ON_MV)
				c->current = c->current + CHARGE_WALL_MA > c->ceiling ? c->ceiling
				                                                      : c->current + CHARGE_WALL_MA;
			else if (low > CHARGE_OFF_MV)
				c->current = c->current <= 2 * CHARGE_WALL_MA ? 0 : c->current - CHARGE_WALL_MA;
			return c->current == 0;
		case POWERD_PATH_PULSED: {
			int drop = (CHARGE_Q_MAX - (int)in->q) * 10;
			int target =
			        CHARGE_PULSE_TARGET - battery_correction(in->dk - CHARGE_TB_OFFSET_DK) - drop;
			if (target > CHARGE_PULSE_TOP)
				target = CHARGE_PULSE_TOP;
			int e = low - target;
			c->step.target = target;
			c->step.e = e;
			if (e < -500)
				c->duty = 100;
			else if (e < -60)
				c->duty += 20;
			else if (e < 10)
				c->duty -= e / 3;
			else
				c->duty -= e;
			if (c->duty < 0)
				c->duty = 0;
			if (c->duty > 100)
				c->duty = 100;
			if (high >= CHARGE_ON_MV && c->duty > CHARGE_DUTY_CAP)
				c->duty = CHARGE_DUTY_CAP;
			c->current = c->ceiling;
			return c->duty <= CHARGE_DUTY_FULL;
		}
		default:
			if (low < CHARGE_ON_MV)
				c->current = c->ceiling;
			else if (low > CHARGE_OFF_MV)
				c->current = 0;
			return c->current == 0;
	}
}

static bool pause(struct charge *c, uint8_t reason) {
	if (c->state != POWERD_CHARGE_INHIBITED)
		c->resume = c->state;
	stop(c);
	return set(c, POWERD_CHARGE_INHIBITED, reason);
}

static bool full(struct charge *c) {
	stop(c);
	c->path = POWERD_PATH_NONE;
	return set(c, POWERD_CHARGE_FULL, POWERD_CHARGE_OK);
}

bool charge_tick(struct charge *c, const struct charge_in *in, uint32_t now) {
	int high = c->high, low = c->low;
	unsigned int was_current = c->current;
	uint8_t was_path = c->path;
	c->high = 0;
	c->low = -1;
	c->step = (struct charge_step){.samples = c->samples,
	        .in_pulse = c->in_pulse,
	        .rest_min = c->rest_min,
	        .low_rest = c->low_rest,
	        .q = in->q,
	        .duty_before = c->duty,
	        .duty_after = c->duty};
	c->samples = c->in_pulse = 0;
	c->rest_min = CHARGE_REST_NONE;
	if (!c->present || !c->supported || c->state == POWERD_CHARGE_FAULT)
		return false;
	/* FW89's own: no fresh reading stops charging (D98). */
	if (low < 0) {
		c->last_high = c->last_low = -1;
		return pause(c, POWERD_CHARGE_NO_VOLTAGE);
	}
	if (!in->temp_ok) {
		c->last_high = c->last_low = -1;
		c->last_dk = -1;
		return pause(c, POWERD_CHARGE_NO_TEMPERATURE);
	}
	c->last_dk = in->dk;
	int corr = correction(in->dk);
	high += corr;
	low += corr;
	c->last_high = high;
	c->last_low = low;

	/* The stock's guard (fact 36), run in every state (D98). */
	if (low > CHARGE_GUARD_MV) {
		if (++c->guard > CHARGE_GUARD_COUNT)
			return charge_fault(c, POWERD_CHARGE_OVERVOLTAGE);
	} else {
		c->guard = 0;
	}
	bool ok = temperature_ok(c, in);
	uint8_t state = c->state;
	if (state == POWERD_CHARGE_INHIBITED) {
		if (c->resume == POWERD_CHARGE_ACTIVE) {
			c->ticks++;
			c->deadline++;
		}
		if (!ok)
			return set(c, state, POWERD_CHARGE_TEMPERATURE);
		/* Back to the saved state, with no current until the next check (fact 35). */
		return set(c, c->resume, POWERD_CHARGE_OK);
	}
	switch (state) {
		case POWERD_CHARGE_WAIT:
			if (high > CHARGE_FULL_MV)
				return full(c);
			if (!ok)
				return pause(c, POWERD_CHARGE_TEMPERATURE);
			if (in->dk - CHARGE_TB_OFFSET_DK + CHARGE_START_DK >= CHARGE_TB_MAX_DK)
				return false;
			start(c, in, low, now);
			c->step.duty_after = c->duty;
			set(c, POWERD_CHARGE_ACTIVE, POWERD_CHARGE_OK);
			return true;
		case POWERD_CHARGE_ACTIVE: {
			c->ticks++;
			if (in->busy)
				c->deadline++;
			bool complete = regulate(c, in, high, low);
			c->step.duty_after = c->duty;
			if (c->ticks >= c->deadline) {
				if (high > CHARGE_FULL_MV)
					return full(c);
				return charge_fault(c, POWERD_CHARGE_TIMEOUT);
			}
			if (!ok)
				return pause(c, POWERD_CHARGE_TEMPERATURE);
			if (complete)
				return full(c);
			return c->current != was_current || c->path != was_path;
		}
		case POWERD_CHARGE_FULL:
			if (high < CHARGE_RESTART_MV)
				return set(c, POWERD_CHARGE_WAIT, POWERD_CHARGE_OK);
			return false;
		default:
			return set(c, POWERD_CHARGE_WAIT, POWERD_CHARGE_OK);
	}
}

uint32_t charge_off_ms(int duty) {
	if (duty <= 0)
		return UINT32_MAX;
	uint32_t ms = CHARGE_PULSE_BASE_MS / (uint32_t)duty;
	if (ms <= CHARGE_PULSE_ROW_MS)
		return 0;
	uint32_t ticks = (ms - CHARGE_PULSE_ROW_MS) * 1000u / CHARGE_OS_TICK_US;
	return ticks * CHARGE_OS_TICK_US / 1000u;
}

bool charge_continuous(const struct charge *c) {
	return c->state == POWERD_CHARGE_ACTIVE && c->path == POWERD_PATH_PULSED && c->current != 0 &&
	       c->duty > 0 && charge_off_ms(c->duty) == 0;
}

static uint32_t period_ms(const struct charge *c) {
	return CHARGE_PULSE_ON_MS + charge_off_ms(c->duty);
}

unsigned int charge_output(struct charge *c, uint32_t now) {
	unsigned int r = 0;
	if (c->state == POWERD_CHARGE_ACTIVE && c->current != 0) {
		if (c->path != POWERD_PATH_PULSED || charge_continuous(c))
			r = c->current;
		else if (c->duty > 0 && (now - c->pulse_t0) % period_ms(c) < CHARGE_PULSE_ON_MS)
			r = c->current;
	}
	c->request = r;
	return r;
}

uint32_t charge_next_ms(const struct charge *c, uint32_t now) {
	if (c->state != POWERD_CHARGE_ACTIVE || c->path != POWERD_PATH_PULSED || c->current == 0 ||
	        c->duty <= 0 || charge_continuous(c))
		return UINT32_MAX;
	uint32_t p = period_ms(c), phase = (now - c->pulse_t0) % p;
	return phase < CHARGE_PULSE_ON_MS ? CHARGE_PULSE_ON_MS - phase : p - phase;
}

const char *charge_state_name(unsigned int state) {
	static const char *const names[] = {"none", "wait", "active", "full", "fault", "inhibited"};
	return state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

const char *charge_reason_name(unsigned int reason) {
	static const char *const names[] = {"ok", "pmic-overvoltage", "overvoltage", "short",
	        "unexpected", "timeout", "temperature", "no-temperature", "no-voltage", "unsupported",
	        "refused"};
	return reason < sizeof(names) / sizeof(names[0]) ? names[reason] : "?";
}

const char *charge_path_name(unsigned int path) {
	static const char *const names[] = {"none", "stepped", "pulsed", "on-off"};
	return path < sizeof(names) / sizeof(names[0]) ? names[path] : "?";
}
