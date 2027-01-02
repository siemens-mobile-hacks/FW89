/* SPDX-License-Identifier: MIT */
/*
 * The charging state machine (doc/powerd.md, "Charging supervision"): the stock EL71v45's
 * (doc/hw/charging.md facts 28-48) on the AMC cycle's L and H (D107), with FW89's stricter
 * handling of missing readings and the guard on top (D98). The PMIC's events don't reach it, as in
 * the stock (facts 7, 40). The SGOLD forms (doc/hw/sgold-s66-charging.md) differ in the regulator's
 * paths, its start and in ending the charge after a pause; tools/re/charge_compare.py runs them
 * against a stock's own code. Pure.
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
	        .last_high = -1,
	        .last_low = -1,
	        .last_dk = -1,
	        .step = {.rest_min = CHARGE_REST_NONE, .low_rest = CHARGE_REST_NONE}};
}

static bool set(struct charge *c, uint8_t state, uint8_t reason) {
	bool changed = c->state != state || c->reason != reason;
	c->state = state;
	c->reason = reason;
	return changed;
}

static bool sgold(const struct charge *c) {
	return c->form != CHARGE_FORM_EL71;
}

void charge_init_form(struct charge *c, uint8_t form, unsigned pulse_ms) {
	charge_init(c);
	c->form = form;
	c->pulse_ms = (uint16_t)pulse_ms;
}

bool charge_present(struct charge *c, int charger, bool allowed) {
	bool present = charger == POWER_CHARGER_CHARGER || charger == POWER_CHARGER_USB;
	bool usb = charger == POWER_CHARGER_USB;
	bool supported = allowed && (charger == POWER_CHARGER_CHARGER || (usb && sgold(c)));
	if (present == c->present && supported == c->supported && usb == c->usb)
		return false;
	charge_init_form(c, c->form, c->pulse_ms);
	c->present = present;
	c->supported = supported;
	c->usb = usb;
	if (present && supported)
		c->state = POWERD_CHARGE_WAIT;
	else if (present)
		set(c, POWERD_CHARGE_INHIBITED, POWERD_CHARGE_UNSUPPORTED);
	return true;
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

static uint8_t not_ok(const struct charge_in *in) {
	return in->q < CHARGE_Q_MIN ? POWERD_CHARGE_NO_VOLTAGE : POWERD_CHARGE_TEMPERATURE;
}

/* Fact 37: stepped when the board correction is non-zero (class 1's +0x14 and the row's +0x60
   are 0), pulsed when the layer-1 state isn't 0x10 (class 1 and the row allow it), else on/off. */
/* The on/off path has no limit on the in-pulse peak (D121): only a call goes there near the top. Below
   CHARGE_ON_MV both paths want about the full current. */
/* The SGOLD stocks test constants of the profile, the supply class and the row there, all 0 for a
   wall charger, not the correction: never stepped (fact 14). */
static uint8_t choose_path(const struct charge *c, const struct charge_in *in, int low) {
	if (c->usb || (!sgold(c) && correction(in->dk) != 0))
		return POWERD_PATH_STEPPED;
	return in->busy || (in->channel && low < CHARGE_ON_MV) ? POWERD_PATH_ONOFF : POWERD_PATH_PULSED;
}

static unsigned path_ceiling(const struct charge *c, uint8_t path) {
	return c->usb ? CHARGE_USB_MA : path == POWERD_PATH_STEPPED ? CHARGE_WALL_MA : CHARGE_NO_LIMIT;
}

/* The stock sets the ceiling only at the start (fact 37). FW89 also lowers it when the path turns
   stepped, and nothing raises it before the next start: a charge begun cold or hot stays at 400 mA. */
static void enter_path(struct charge *c, uint8_t path) {
	c->path = path;
	if (path_ceiling(c, path) < c->ceiling)
		c->ceiling = path_ceiling(c, path);
	if (c->current > c->ceiling)
		c->current = c->ceiling;
}

static bool regulate(struct charge *c, const struct charge_in *in, int high, int low);

static void begin(struct charge *c, const struct charge_in *in, int low) {
	c->path = choose_path(c, in, low);
	c->ceiling = path_ceiling(c, c->path);
	bool weak = low < CHARGE_LOW_START_MV;
	c->current = weak ? c->ceiling : 0;
	c->duty = weak ? CHARGE_DUTY_LOW : CHARGE_DUTY_START;
}

static void start(struct charge *c, const struct charge_in *in, int high, int low) {
	c->ticks = 0;
	c->deadline = CHARGE_DEADLINE_TICKS;
	begin(c, in, low);
	if (sgold(c)) {
		/* Full current and half the duty unless H is at the pulsed path's limit already, then
		   at once the first step (A0AA6BAC). */
		bool below = high < CHARGE_S66_PULSE_L_MV;
		c->current = below ? c->ceiling : 0;
		c->duty = below ? CHARGE_S66_DUTY_HALF : CHARGE_DUTY_START;
		regulate(c, in, high, low);
	}
}

const char *charge_peak_name(uint8_t peak) {
	static const char *const names[] = {"none", "hold", "back-off", "hard"};
	return peak < sizeof(names) / sizeof(names[0]) ? names[peak] : "?";
}

/* The in-pulse limit (D121, core.h). */
/* Only a limit that lowers the regulator's duty is recorded (logged as "peak limit="): the
   owner's 4332 mV at 03:03:14 came with the regulator's own fall to full (64 > 2), which the log
   called a back-off. */
static void peak_limit(struct charge *c, int high, int before) {
	int over = high - CHARGE_PEAK_MV, most = before, kind;
	if (high > CHARGE_PEAK_HARD_MV) {
		most = before - (over > CHARGE_PEAK_HARD_STEP ? over : CHARGE_PEAK_HARD_STEP);
		kind = 3;
	} else if (high > CHARGE_PEAK_MV) {
		most = before - CHARGE_PEAK_STEP;
		kind = 2;
	} else if (high > CHARGE_PEAK_HOLD_MV) {
		kind = 1;
	} else {
		return;
	}
	if (most < 0)
		most = 0;
	if (c->duty > most) {
		c->duty = most;
		c->step.peak = (uint8_t)kind;
	}
}

/* The SGOLD paths (S66 A0AA69BC pulsed, A0AA6D14 on-off; SL65 A125CF6C, A125D31C). */
static bool regulate_sgold(struct charge *c, const struct charge_in *in, int high, int low) {
	switch (c->path) {
		case POWERD_PATH_PULSED: {
			int before = c->duty;
			if (low > CHARGE_S66_PULSE_L_MV || high > CHARGE_S66_PULSE_H_MV) {
				c->duty = c->duty >= CHARGE_S66_DUTY_STEP ? c->duty - CHARGE_S66_DUTY_STEP : 0;
			} else {
				c->duty += low < CHARGE_S66_FAST_MV ? CHARGE_S66_DUTY_STEP : 1;
				if (c->duty > 100)
					c->duty = 100;
			}
			if (c->form == CHARGE_FORM_S65) {
				c->uncapped = high < CHARGE_OFF_MV; /* SL65 A125D020 */
			} else {
				if (low < CHARGE_S66_ON_MV) /* S66 A0AA6A6C */
					c->uncapped = true;
				if (low > CHARGE_OFF_MV)
					c->uncapped = false;
			}
			if (c->duty > CHARGE_DUTY_CAP && !c->uncapped)
				c->duty = CHARGE_DUTY_CAP;
			peak_limit(c, high, before);
			c->current = c->ceiling;
			return c->duty <= CHARGE_DUTY_FULL;
		}
		case POWERD_PATH_STEPPED: /* USB power */
			if (low < CHARGE_S66_ON_MV && c->current < c->ceiling)
				c->current += CHARGE_USB_STEP_MA;
			else if (low > CHARGE_OFF_MV)
				c->current = c->current <= 2 * CHARGE_USB_STEP_MA ? 0 : c->current - CHARGE_USB_STEP_MA;
			return c->current == 0;
		default: {
			int below = in->dk < CHARGE_S66_ONOFF_DK ? CHARGE_S66_ONOFF_DK - in->dk : 0;
			/* In between the stocks call nothing, so the line stays as the pulses left it. */
			c->keep = low >= CHARGE_S66_ON_MV - below && low <= CHARGE_OFF_MV;
			if (low < CHARGE_S66_ON_MV - below)
				c->current = c->ceiling;
			else if (low > CHARGE_OFF_MV)
				c->current = 0;
			return c->current == 0;
		}
	}
}

/* One step of the regulator (facts 37, 38). Returns true when it is complete (full). */
static bool regulate(struct charge *c, const struct charge_in *in, int high, int low) {
	uint8_t path = choose_path(c, in, low);
	if (path != c->path)
		enter_path(c, path);
	c->keep = false;
	if (sgold(c))
		return regulate_sgold(c, in, high, low);
	switch (c->path) {
		case POWERD_PATH_STEPPED:
			if (low < CHARGE_ON_MV)
				c->current = c->current + CHARGE_WALL_MA > c->ceiling ? c->ceiling
				                                                      : c->current + CHARGE_WALL_MA;
			else if (low > CHARGE_OFF_MV)
				c->current = c->current <= 2 * CHARGE_WALL_MA ? 0 : c->current - CHARGE_WALL_MA;
			return c->current == 0;
		case POWERD_PATH_PULSED: {
			int before = c->duty;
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
			peak_limit(c, high, before);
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

/* From a check without current: the pulses' voltage goes. False where the steady path isn't
 * allowed. */
static bool steady_start(struct charge *c) {
	if (sgold(c) || c->probe.unlimited)
		return false;
	c->path = POWERD_PATH_STEADY;
	c->ceiling = CHARGE_STEADY_MA;
	c->current = 0;
	c->duty = 0;
	c->probe.stage = PROBE_NONE;
	return true;
}

/* Never up again: code 2 is 50 mA below its step, enough to go to and fro. */
static void steady_down(struct charge *c) {
	c->ceiling = c->current =
	        c->current <= CHARGE_STEADY_LOW_MA ? 0 : c->current - CHARGE_STEADY_STEP_MA;
}

static int max(int a, int b) {
	return a > b ? a : b;
}

static bool probe_next(struct charge *c, uint8_t stage, unsigned current) {
	c->probe.stage = stage;
	c->current = current;
	return true;
}

static bool probe_over(struct charge *c, bool unlimited) {
	c->probe.unlimited = unlimited;
	if (unlimited)
		c->probe.limited = false;
	c->probe.stage = PROBE_NONE;
	return false;
}

/* One check of the probe (core.h). True while the next one still belongs to it. */
static bool steady_probe(struct charge *c, int low) {
	struct charge_probe *p = &c->probe;
	int before = p->last;
	p->last = low;
	switch (p->stage) {
		case PROBE_REST:
			p->rest = max(p->rest, low);
			if (p->rounds && before - low < CHARGE_PROBE_BIG_MV)
				p->plain = true;
			return probe_next(c, PROBE_LOW, CHARGE_STEADY_LOW_MA);
		case PROBE_LOW: {
			p->low = max(p->low, low);
			p->rounds++;
			if (low - before < CHARGE_PROBE_BIG_MV)
				p->plain = true;
			else if (low > CHARGE_PEAK_MV && low - p->rest >= CHARGE_PROBE_BIG_MV)
				return probe_over(c, true); /* not again at this voltage */
			if (p->plain && low > CHARGE_OFF_MV)
				return probe_over(c, false); /* the end already */
			if (p->rounds < CHARGE_PROBE_ROUNDS || (!p->plain && p->rounds < CHARGE_PROBE_MOST))
				return probe_next(c, PROBE_REST, 0);
			if (!p->plain)
				return probe_over(c, true);
			int lift = (p->low - p->rest) * CHARGE_STEADY_MA / CHARGE_PROBE_LOW_MA;
			if (!p->limited)
				p->lift = lift;
			p->held = p->rest + lift > CHARGE_PEAK_MV;
			if (p->held) {
				c->ceiling = CHARGE_STEADY_LOW_MA;
				p->held_ticks = 0;
				return probe_over(c, false);
			}
			p->rounds = 0;
			return probe_next(c, p->limited ? PROBE_NONE : PROBE_TOP, CHARGE_STEADY_MA);
		}
		case PROBE_TOP:
		case PROBE_BACK: {
			bool top = p->stage == PROBE_TOP;
			int high = top ? low : before, lift = high - p->rest;
			if (top)
				p->top = max(p->top, low);
			else
				p->low = max(p->low, low);
			if (lift < CHARGE_PROBE_MIN_MV ||
			        (top ? low - before : before - low) * CHARGE_PROBE_PART >= lift) {
				p->limited = true;
				p->lift = p->top - p->rest;
				p->stage = PROBE_NONE;
				c->current = CHARGE_STEADY_MA;
				return !top; /* this check's L counts only with that current */
			}
			if (!top)
				return probe_next(c, PROBE_TOP, CHARGE_STEADY_MA);
			if (low > CHARGE_PEAK_MV || ++p->rounds >= CHARGE_PROBE_MOST)
				return probe_over(c, true);
			return probe_next(c, PROBE_BACK, CHARGE_STEADY_LOW_MA);
		}
		default:
			return false;
	}
}

/* The last reading once more: never more current for it, and no verdict of the probe, whose
 * current may be any while the limit isn't proven. Down as the stock's pulses go on it, whose
 * target falls by 10 mV for each step of Q (fact 38). */
static bool steady_unread(struct charge *c, const struct charge_in *in, int low) {
	if (c->probe.stage != PROBE_NONE || c->current == 0) {
		c->probe.stage = PROBE_NONE; /* from the start with the next reading */
		c->current = 0;
		return false;
	}
	if (low > CHARGE_OFF_MV - (CHARGE_Q_MAX - (int)in->q) * 10)
		steady_down(c);
	return c->current == 0;
}

/* Runs to the charge's end, in a call and on a cold or hot board too: its current is below every
   other path's, and it has no pulses. True when complete. */
static bool regulate_steady(struct charge *c, int high, int low) {
	struct charge_probe *p = &c->probe;
	if (p->held && c->current != 0 && p->stage == PROBE_NONE &&
	        ++p->held_ticks >= CHARGE_HOLD_TICKS && low <= CHARGE_OFF_MV) {
		c->ceiling = CHARGE_STEADY_MA;
		c->current = 0;
		p->stage = PROBE_NONE;
		return false;
	}
	if (c->current == 0 && p->stage != PROBE_REST) { /* a start, or a pause came in between */
		p->stage = PROBE_REST;
		p->rounds = 0;
		p->plain = false;
		p->rest = p->low = p->top = -1;
	}
	if (steady_probe(c, low))
		return false;
	if (p->unlimited)
		c->current = 0;
	else if (low > CHARGE_OFF_MV || high > CHARGE_PEAK_MV)
		steady_down(c);
	else if (low < CHARGE_ON_MV && c->current < c->ceiling)
		c->current += CHARGE_STEADY_STEP_MA;
	return c->current == 0;
}

/* In the charge that found "not limited": whether the pulses of that same current would keep below
   the hard limit. Later charges start with pulses as without the steady path, on peak_limit()
   alone. */
static bool pulses_fit(const struct charge_probe *p) {
	return p->rest + (p->low - p->rest) * CHARGE_PULSE_LIFT_X10 / 10 <= CHARGE_PEAK_HARD_MV;
}

int charge_lift_mv(const struct charge *c) {
	if (c->path != POWERD_PATH_STEADY || c->probe.lift <= 0)
		return DISPLAY_LIFT_MV;
	return c->probe.lift * (int)c->current / CHARGE_STEADY_MA;
}

/* SGOLD ends the charge at a pause: its state 9 goes on to 6 and 1, which starts again only below
   the restart voltage (S66 A11C1D78, SL65 A122BF4C). */
static bool pause(struct charge *c, uint8_t reason) {
	if (sgold(c)) {
		c->resume = POWERD_CHARGE_WAIT;
		c->hold = true;
		c->path = POWERD_PATH_NONE;
	} else if (c->state != POWERD_CHARGE_INHIBITED) {
		c->resume = c->state;
	}
	stop(c);
	return set(c, POWERD_CHARGE_INHIBITED, reason);
}

static bool full(struct charge *c) {
	stop(c);
	c->path = POWERD_PATH_NONE;
	c->full_ticks = 0;
	return set(c, POWERD_CHARGE_FULL, POWERD_CHARGE_OK);
}

/* Whether the sampler has stopped: the last cycle's values would hold until the time limit. */
static bool stale(struct charge *c, bool fresh) {
	if (fresh)
		c->stale = 0;
	else if (charge_amc_period(c) == AMC_FAST_MS && c->stale < CHARGE_STALE_CHECKS)
		c->stale++;
	return c->stale >= CHARGE_STALE_CHECKS;
}

/* Camped, the stock converts once per paging block, so at a high duty its L is mostly a sample in a
   pulse (doc/hw/charging-overvoltage.md); FW89 samples densely and takes the lowest of the in-pulse
   ones. */
static int cycle_low(const struct amc_cycle *cycle, bool radio) {
	return radio && cycle->pulse_low > 0 ? cycle->pulse_low : cycle->low;
}

bool charge_early(const struct charge *c, const struct amc_cycle *cycle, bool radio) {
	return c->state == POWERD_CHARGE_ACTIVE && c->path == POWERD_PATH_STEADY && c->current != 0 &&
	       c->probe.stage != PROBE_NONE &&
	       cycle_low(cycle, radio) + correction(c->last_dk) > CHARGE_PEAK_MV;
}

bool charge_tick(struct charge *c, const struct charge_in *in, uint32_t now) {
	(void)now;
	int high = in->cycle.high, low = cycle_low(&in->cycle, in->radio);
	unsigned int was_current = c->current;
	uint8_t was_path = c->path;
	c->step = (struct charge_step){.samples = in->cycle.n,
	        .in_pulse = in->cycle.in_pulse,
	        .bursts = in->cycle.bursts,
	        .rest_min = in->cycle.rest_min,
	        .low_rest = in->cycle.low_rest,
	        .q = in->q,
	        .duty_before = c->duty,
	        .duty_after = c->duty,
	        .pulse_l = low != in->cycle.low};
	if (!c->present || !c->supported || c->state == POWERD_CHARGE_FAULT)
		return false;
	bool fresh = in->cycles != c->cycles;
	c->cycles = in->cycles;
	/* FW89's own: no battery sample since the supply came stops charging (D98); afterwards the
	   last cycle's values hold, as in the stock, and Q falls (fact 42). */
	if ((sgold(c) && stale(c, fresh)) || low < 0) {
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
			return set(c, state, not_ok(in));
		/* Back to the saved state, with no current until the next check (fact 35). */
		return set(c, c->resume, POWERD_CHARGE_OK);
	}
	switch (state) {
		case POWERD_CHARGE_WAIT:
			if (c->hold) {
				if (high >= CHARGE_RESTART_MV)
					return false;
				c->hold = false;
				return true;
			}
			if (high > CHARGE_FULL_MV)
				return full(c);
			if (!ok)
				return pause(c, not_ok(in));
			if (in->dk - CHARGE_TB_OFFSET_DK + CHARGE_START_DK >= CHARGE_TB_MAX_DK)
				return set(c, POWERD_CHARGE_WAIT, POWERD_CHARGE_TEMPERATURE);
			start(c, in, high, low);
			c->restart = 0;
			c->pulses_done = false;
			if (low >= CHARGE_STEADY_START_MV)
				steady_start(c);
			c->step.duty_after = c->duty;
			set(c, POWERD_CHARGE_ACTIVE, POWERD_CHARGE_OK);
			return true;
		case POWERD_CHARGE_ACTIVE: {
			c->ticks++;
			if (in->busy)
				c->deadline++;
			bool was_steady = c->path == POWERD_PATH_STEADY;
			bool complete = !was_steady ? regulate(c, in, high, low)
			                : fresh     ? regulate_steady(c, high, low)
			                            : steady_unread(c, in, low);
			if (!was_steady) {
				c->pulses_done = complete;
				if ((complete || high > CHARGE_PEAK_MV) && steady_start(c))
					complete = false;
			} else if (c->probe.unlimited && !c->pulses_done && pulses_fit(&c->probe)) {
				/* As without the steady path, from the pulses' start, in what is left of the time.
				 */
				begin(c, in, low);
				complete = false;
			}
			c->step.duty_after = c->duty;
			c->unread = complete && !fresh;
			if (c->ticks >= c->deadline) {
				if (high > CHARGE_FULL_MV)
					return full(c);
				return charge_fault(c, POWERD_CHARGE_TIMEOUT);
			}
			/* The steady path's end isn't put off: it would probe again after the pause. */
			if (complete && was_steady)
				return full(c);
			if (!ok)
				return pause(c, not_ok(in));
			if (complete)
				return full(c);
			return c->current != was_current || c->path != was_path;
		}
		case POWERD_CHARGE_FULL:
			c->full_ticks++;
			if (!sgold(c) && !c->probe.unlimited && !c->unread && !c->restart &&
			        high < CHARGE_RESTART_MV && c->full_ticks <= CHARGE_FUTILE_FULL_TICKS &&
			        c->ticks < CHARGE_FUTILE_TICKS)
				c->restart = high - CHARGE_FUTILE_DROP_MV;
			if (high < (c->restart ? c->restart : CHARGE_RESTART_MV))
				return set(c, POWERD_CHARGE_WAIT, POWERD_CHARGE_OK);
			return false;
		default:
			return set(c, POWERD_CHARGE_WAIT, POWERD_CHARGE_OK);
	}
}

unsigned charge_s66_on_ticks(unsigned pulse_ms) {
	return pulse_ms * 1000u / CHARGE_OS_TICK_US;
}

unsigned charge_s66_off_ticks(unsigned pulse_ms, int duty) {
	if (duty <= 0)
		return 0;
	uint32_t period = pulse_ms * 100u / (uint32_t)duty * 1000u / CHARGE_OS_TICK_US;
	unsigned on = charge_s66_on_ticks(pulse_ms);
	return period > on ? period - on : 0;
}

unsigned charge_off_ticks(int duty) {
	if (duty <= 0)
		return 0;
	uint32_t ms = CHARGE_PULSE_BASE_MS / (uint32_t)duty;
	if (ms <= CHARGE_PULSE_ROW_MS)
		return 0;
	return (ms - CHARGE_PULSE_ROW_MS) * 1000u / CHARGE_OS_TICK_US;
}

uint32_t charge_off_ms(int duty) {
	return charge_off_ticks(duty) * CHARGE_OS_TICK_US / 1000u;
}

static bool pulsing(const struct charge *c) {
	return c->state == POWERD_CHARGE_ACTIVE && c->path == POWERD_PATH_PULSED && c->current != 0;
}

unsigned int charge_output(struct charge *c) {
	unsigned int r = 0;
	if (c->state == POWERD_CHARGE_ACTIVE && c->current != 0 &&
	        (c->path != POWERD_PATH_PULSED || c->duty > 0))
		r = c->current;
	c->request = r;
	return r;
}

void charge_pulse_ticks(const struct charge *c, unsigned *on, unsigned *off) {
	*on = *off = 0;
	if (!pulsing(c) || c->duty <= 0)
		return;
	if (sgold(c)) {
		*on = charge_s66_on_ticks(c->pulse_ms);
		*off = charge_s66_off_ticks(c->pulse_ms, c->duty);
		if (c->form == CHARGE_FORM_S65 && *off != 0)
			++*off; /* its tick wraps after the period, not at it (SL65 A125D274) */
		return;
	}
	*on = CHARGE_PULSE_ON_TICKS;
	*off = charge_off_ticks(c->duty);
}

bool charge_near_target(const struct charge *c) {
	return c->state == POWERD_CHARGE_ACTIVE && c->step.target && !c->step.pulse_l &&
	       c->step.e >= -60 && c->step.e < 10;
}

uint32_t charge_amc_period(const struct charge *c) {
	return c->state == POWERD_CHARGE_WAIT || c->state == POWERD_CHARGE_ACTIVE ? AMC_FAST_MS
	                                                                          : AMC_SLOW_MS;
}

unsigned charge_status(const struct charge *c) {
	switch (c->state) {
		case POWERD_CHARGE_WAIT:
			return 1;
		case POWERD_CHARGE_ACTIVE:
			return 2;
		case POWERD_CHARGE_FULL:
			return 3;
		case POWERD_CHARGE_FAULT:
			return 4;
		case POWERD_CHARGE_INHIBITED:
			return 5;
		default:
			return 0;
	}
}

bool charge_supplies(uint8_t state, uint8_t reason) {
	return state != POWERD_CHARGE_FAULT && state != POWERD_CHARGE_INHIBITED &&
	       !(state == POWERD_CHARGE_WAIT && reason == POWERD_CHARGE_TEMPERATURE);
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
	static const char *const names[] = {"none", "stepped", "pulsed", "on-off", "steady"};
	return path < sizeof(names) / sizeof(names[0]) ? names[path] : "?";
}

void charger_settle_init(struct charger_settle *s, uint8_t now_state) {
	*s = (struct charger_settle){.stable = now_state, .pending = now_state};
}

uint8_t charger_settle(struct charger_settle *s, uint8_t raw, uint32_t now_ms) {
	if (raw == POWER_CHARGER_NONE) {
		s->stable = s->pending = POWER_CHARGER_NONE;
		return s->stable;
	}
	if (raw != s->pending) {
		s->pending = raw;
		s->since = now_ms;
	}
	if (s->pending != s->stable && now_ms - s->since >= CHARGER_SETTLE_MS)
		s->stable = s->pending;
	return s->stable;
}

uint8_t charger_settle_events(struct charger_settle *s, bool removed, uint8_t raw, uint32_t now_ms) {
	if (removed)
		(void)charger_settle(s, POWER_CHARGER_NONE, now_ms);
	return charger_settle(s, raw, now_ms);
}

uint32_t charger_settle_wait_ms(const struct charger_settle *s, uint32_t now_ms) {
	if (s->pending == s->stable)
		return UINT32_MAX;
	uint32_t t = now_ms - s->since;
	return t >= CHARGER_SETTLE_MS ? 0 : CHARGER_SETTLE_MS - t;
}

static bool charge_normal(const struct charge *c) {
	return c->reason == POWERD_CHARGE_OK && c->state != POWERD_CHARGE_NONE;
}

void charge_report_next(struct charge_report *r, uint32_t now) {
	r->since = now;
	r->seen = r->seen_peaks = 0;
	r->checks = r->changes = r->peaks = 0;
	r->high = r->low = -1;
}

unsigned charge_report(struct charge_report *r, const struct charge *c, int ret, bool check,
        uint32_t now) {
	unsigned what = 0, state = 1u << c->state, peak = check ? c->step.peak : 0;
	bool changed = !r->on || c->state != r->state || c->reason != r->reason;
	bool answer = r->on && ret != r->ret;

	if (!r->on || c->state == POWERD_CHARGE_NONE)
		charge_report_next(r, now);
	r->on = true;
	if (c->path == POWERD_PATH_STEADY && (r->path != c->path || r->current != c->current))
		what = CHARGE_REPORT_STATE | CHARGE_REPORT_STEP;
	r->path = c->path;
	r->current = c->current;
	r->state = c->state;
	r->reason = c->reason;
	r->ret = ret;
	r->changes += changed;
	if ((changed && !charge_normal(c)) || answer)
		what |= CHARGE_REPORT_STATE;
	else if (changed && !(r->seen & state))
		what |= CHARGE_REPORT_STATE;
	if (what && (ret < 0 || (c->reason != POWERD_CHARGE_OK && c->state != POWERD_CHARGE_NONE)))
		what |= CHARGE_REPORT_DETAIL;
	if (what && charge_normal(c))
		r->seen |= state;
	if (peak) {
		r->peaks++;
		if (!(r->seen_peaks & 1u << peak))
			what |= CHARGE_REPORT_PEAK;
		r->seen_peaks |= 1u << peak;
	}
	if (!check)
		return what;
	r->checks++;
	if (c->last_high > r->high)
		r->high = c->last_high;
	if (c->last_low >= 0 && (r->low < 0 || c->last_low < r->low))
		r->low = c->last_low;
	if (now - r->since >= CHARGE_REPORT_MS)
		what |= CHARGE_REPORT_SUM;
	return what;
}

bool charge_check_due(const struct charge *c, uint8_t *state, uint32_t *last, uint32_t now) {
	if (c->step.duty_before == c->step.duty_after && !c->step.peak && c->state == *state &&
	        now - *last < 60000u)
		return false;
	*state = c->state;
	*last = now;
	return true;
}
