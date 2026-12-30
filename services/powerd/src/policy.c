/* SPDX-License-Identifier: MIT */
/* powerd's timers, alerts and start mode (core.h). Pure. */
#include <errno.h>
#include <stdint.h>
#include <platform/display.h>

#include "core.h"

static bool reached(uint32_t now, uint32_t at) {
	return (int32_t)(now - at) >= 0;
}

void policy_init(struct policy *p, const struct policy_cfg *cfg, uint32_t now) {
	/* Dark until the UI has drawn its first frame and sends the first activity. */
	*p = (struct policy){.cfg = *cfg, .last_key = now, .screen = POWERD_SCREEN_OFF};
}

uint32_t policy_activity(struct policy *p, uint32_t now) {
	p->last_key = now;
	p->lock_sent = false;
	p->off_due = false;
	if (p->screen == POWERD_SCREEN_ON)
		/* A key tries again a light that has failed for good. */
		return p->fade_blocked ? POLICY_ACT_BACKLIGHT : 0;
	p->screen = POWERD_SCREEN_ON;
	return POLICY_ACT_SCREEN;
}

uint32_t policy_screen_off_in(struct policy *p, uint32_t delay_ms, uint32_t now) {
	if (!delay_ms)
		return policy_screen_off(p);
	p->off_due = true;
	p->off_at = now + delay_ms;
	return 0;
}

uint32_t policy_screen_off(struct policy *p) {
	p->off_due = false;
	if (p->screen == POWERD_SCREEN_OFF)
		return 0;
	p->screen = POWERD_SCREEN_OFF;
	return POLICY_ACT_SCREEN;
}

uint32_t policy_configure(struct policy *p, const struct policy_cfg *cfg, uint32_t now) {
	p->cfg = *cfg;
	return policy_activity(p, now) | POLICY_ACT_SCREEN;
}

uint32_t policy_inhibit(struct policy *p, bool on, uint32_t now) {
	if (p->inhibit == on)
		return 0;
	p->inhibit = on;
	return on ? 0 : policy_activity(p, now) | POLICY_ACT_SCREEN;
}

uint32_t policy_tick(struct policy *p, uint32_t now) {
	uint32_t act = 0;

	if (p->empty_due && !p->shutdown_sent && reached(now, p->empty_at + POLICY_EMPTY_GRACE_MS)) {
		p->shutdown_sent = true;
		act |= POLICY_ACT_SHUTDOWN;
	}
	if (p->alert == POWERD_ALERT_LOW && p->low_warnings == 1 &&
	        reached(now, p->low_at + POLICY_LOW_REPEAT_MS)) {
		p->low_warnings++;
		act |= POLICY_ACT_ALERT_LOW;
	}
	if (p->bl_retry && reached(now, p->bl_retry_at)) {
		p->bl_retry = false;
		act |= POLICY_ACT_BACKLIGHT;
	}
	if (p->inhibit)
		return act;
	if (p->off_due && reached(now, p->off_at))
		act |= policy_screen_off(p);
	uint32_t dim_at = p->last_key + p->cfg.backlight_ms;
	if (p->screen == POWERD_SCREEN_ON && reached(now, dim_at)) {
		p->screen = POWERD_SCREEN_DIM;
		p->dim_pwm = DISPLAY_DIM_PWM;
		p->fade_blocked = false;
		act |= POLICY_ACT_SCREEN;
	}
	if (p->screen == POWERD_SCREEN_DIM) {
		uint32_t off_at = dim_at + POLICY_DIM_MS;
		if (reached(now, off_at)) {
			p->screen = POWERD_SCREEN_OFF;
			p->off_due = false;
			act |= POLICY_ACT_SCREEN;
		} else if (!p->fade_blocked) {
			/* Skip missed steps without moving the off deadline. */
			uint32_t pwm = 1u + (off_at - now - 1u) / POLICY_FADE_MS;
			if (pwm < p->dim_pwm) {
				p->dim_pwm = (uint8_t)pwm;
				if (!(act & POLICY_ACT_SCREEN) && !p->bl_retry)
					act |= POLICY_ACT_BACKLIGHT;
			}
		}
	}
	if (p->cfg.autolock_ms && !p->lock_sent && !p->charge_mode &&
	        reached(now, p->last_key + p->cfg.autolock_ms)) {
		p->lock_sent = true;
		act |= POLICY_ACT_AUTOLOCK;
	}
	return act;
}

uint32_t policy_battery(struct policy *p, int percent, bool empty_mv, bool charging, uint32_t now) {
	uint32_t act = 0;
	uint8_t level = POWERD_ALERT_NONE;

	if (!charging && empty_mv)
		level = POWERD_ALERT_EMPTY;
	else if (!charging && percent <= POLICY_LOW_PERCENT)
		level = POWERD_ALERT_LOW;
	if (percent > POLICY_LOW_PERCENT)
		p->low_warnings = 0;
	if (level == POWERD_ALERT_LOW && p->alert != POWERD_ALERT_LOW)
		p->low_at = now;

	if (level == POWERD_ALERT_EMPTY && p->alert != POWERD_ALERT_EMPTY) {
		p->empty_due = true;
		p->empty_at = now;
		p->low_warnings = 2;
		act |= POLICY_ACT_ALERT_EMPTY;
	} else if (level == POWERD_ALERT_LOW && p->low_warnings == 0) {
		p->low_warnings = 1;
		act |= POLICY_ACT_ALERT_LOW;
	}
	if (level != POWERD_ALERT_EMPTY)
		p->empty_due = false;
	if (level != p->alert) {
		p->alert = level;
		act |= POLICY_ACT_LEVEL;
	}
	return act;
}

uint32_t policy_sample(struct policy *p, struct gauge *g, struct powerd_battery *b, int raw,
        enum power_charger charger, bool loaded, uint32_t now) {
	b->charger = (uint8_t)charger;
	/* A latched fault cuts the current even with the cable still present. An inhibited supply
	   (USB, a paused charger, a phone whose stock charging isn't decoded) and one that waits for
	   the battery to cool charge nothing either: the alerts, the switch-off and the falling gauge
	   stay (owner decision S3, D120). */
	enum gauge_supply supply = GAUGE_BATTERY;
	if (charger != POWER_CHARGER_NONE)
		supply = charge_supplies(b->charge, b->charge_reason) ? GAUGE_SUPPLIED : GAUGE_FAULT;
	b->charging = supply == GAUGE_SUPPLIED;
	if (raw >= 0) {
		gauge_add(g, raw, supply, loaded, now);
		b->mv = (uint16_t)gauge_mv(g);
		b->raw_mv = (uint16_t)raw;
		b->offset_mv = (int16_t)g->offset[loaded];
		b->percent = (uint8_t)gauge_percent(g);
		b->capacity = (uint8_t)g->capacity;
		b->loaded = loaded;
	} else if (!b->charging) {
		/* A failed ADC read must not revoke a pending shutdown. A confirmed
		 * external supply cancels it even if no voltage is available. */
		return 0;
	}
	/* No low alert from the start's first readings (gauge_seeding); the empty test has its own
	   holds. */
	int level = gauge_seeding(g) && b->percent <= POLICY_LOW_PERCENT ? POLICY_LOW_PERCENT + 1
	                                                                 : b->percent;
	uint32_t act = policy_battery(p, level, gauge_empty(g), b->charging, now);
	b->alert = p->alert;
	return act;
}

void policy_rested(struct policy *p, int mv, uint32_t now) {
	if (p->rested_n && now - p->rested_at < POLICY_RESTED_MS) {
		uint16_t *last = &p->rested[(p->rested_n - 1u) % POLICY_RESTED];
		if (mv > *last)
			*last = (uint16_t)mv;
		return;
	}
	p->rested[p->rested_n++ % POLICY_RESTED] = (uint16_t)mv;
	p->rested_at = now;
}

void policy_rested_forget(struct policy *p) {
	p->rested_n = 0;
}

int policy_rested_high(const struct policy *p) {
	int high = -1;

	for (unsigned int i = 0; p->rested_n >= POLICY_RESTED && i < POLICY_RESTED; i++)
		if (p->rested[i] > high)
			high = p->rested[i];
	return high;
}

uint32_t policy_detach_ms(const struct powerd_battery *b) {
	return b->alert == POWERD_ALERT_EMPTY ? POLICY_DETACH_EMPTY_MS : POLICY_DETACH_MS;
}

uint32_t policy_collapse(
        struct policy *p, struct gauge *g, struct powerd_battery *b, int low, int high) {
	if (b->charging || p->shutdown_sent || low > POLICY_COLLAPSE_LOW_MV || high < 0 ||
	        high >= POLICY_COLLAPSE_HIGH_MV)
		return 0;
	gauge_set_empty(g);
	p->empty_due = false;
	p->low_warnings = 2;
	p->shutdown_sent = true;
	p->alert = b->alert = POWERD_ALERT_EMPTY;
	b->capacity = b->percent = 0;
	return POLICY_ACT_LEVEL | POLICY_ACT_SHUTDOWN;
}

bool policy_reads_cycle(enum power_charger charger, uint8_t state, uint8_t reason) {
	return charger != POWER_CHARGER_NONE && charge_supplies(state, reason);
}

bool policy_update_allowed(const struct powerd_battery *b) {
	return b->percent >= POWERD_UPDATE_PERCENT;
}

static uint32_t until(uint32_t now, uint32_t at) {
	return reached(now, at) ? 0 : at - now;
}

uint32_t policy_wait_ms(const struct policy *p, uint32_t now) {
	uint32_t wait = UINT32_MAX, t;

	if (p->empty_due && !p->shutdown_sent &&
	        (t = until(now, p->empty_at + POLICY_EMPTY_GRACE_MS)) < wait)
		wait = t;
	if (p->alert == POWERD_ALERT_LOW && p->low_warnings == 1 &&
	        (t = until(now, p->low_at + POLICY_LOW_REPEAT_MS)) < wait)
		wait = t;
	if (p->bl_retry && (t = until(now, p->bl_retry_at)) < wait)
		wait = t;
	if (p->inhibit)
		return wait;
	if (p->off_due && (t = until(now, p->off_at)) < wait)
		wait = t;
	uint32_t dim_at = p->last_key + p->cfg.backlight_ms;
	if (p->screen == POWERD_SCREEN_ON && (t = until(now, dim_at)) < wait)
		wait = t;
	if (p->screen == POWERD_SCREEN_DIM) {
		uint32_t next = dim_at + POLICY_DIM_MS;
		if (!p->fade_blocked)
			next -= (p->dim_pwm - 1u) * POLICY_FADE_MS;
		if ((t = until(now, next)) < wait)
			wait = t;
	}
	if (p->cfg.autolock_ms && !p->lock_sent && !p->charge_mode &&
	        (t = until(now, p->last_key + p->cfg.autolock_ms)) < wait)
		wait = t;
	return wait;
}

unsigned int policy_level(const struct policy *p) {
	switch (p->screen) {
		case POWERD_SCREEN_ON:
			return p->cfg.brightness;
		case POWERD_SCREEN_DIM:
			return p->cfg.brightness < POLICY_DIM_LEVEL ? p->cfg.brightness : POLICY_DIM_LEVEL;
		default:
			return 0;
	}
}

bool policy_backlight_result(struct policy *p, int ret, bool fresh, uint32_t now) {
	if (fresh)
		p->bl_tries = 0;
	p->bl_retry = false;
	if (ret >= 0) {
		p->fade_blocked = false;
		return false;
	}
	bool refused = ret == -EPERM || ret == -ENODEV || ret == -EINVAL;
	if (!refused && p->bl_tries < POLICY_BACKLIGHT_TRIES) {
		p->bl_tries++;
		p->bl_retry = true;
		p->bl_retry_at = now + POLICY_BACKLIGHT_RETRY_MS;
	}
	p->fade_blocked = !p->bl_retry;
	return !refused;
}

enum power_start policy_start_reason(enum power_start reason, bool offline, bool restart) {
	if (offline)
		return POWER_START_CHARGER;
	return restart ? POWER_START_KEY : reason;
}

int policy_start_min(enum power_start reason, int start_min_mv, int empty_mv) {
	return reason == POWER_START_ALARM && empty_mv > start_min_mv ? empty_mv : start_min_mv;
}

int policy_start_mode(enum power_start reason, bool charger, int mv, int start_min_mv) {
	/* The PMIC's start reason is latched. Removal may have happened before
	   powerd sampled the charger, leaving no transition for charger_changed(). */
	if (reason == POWER_START_CHARGER)
		return charger ? POWERD_MODE_CHARGE : -1;
	if (mv >= POLICY_PLAUSIBLE_MV && mv <= start_min_mv)
		return charger ? POWERD_MODE_CHARGE : -1;
	return reason == POWER_START_ALARM ? POWERD_MODE_ALARM : POWERD_MODE_NORMAL;
}

const char *policy_mode_name(int mode) {
	return mode == POWERD_MODE_CHARGE  ? "charge"
	       : mode == POWERD_MODE_ALARM ? "alarm"
	       : mode < 0                  ? "off"
	                                   : "normal";
}

const char *policy_screen_name(unsigned int state) {
	static const char *const names[] = {"on", "dim", "off"};
	return state < 3 ? names[state] : "?";
}

const char *policy_alert_name(unsigned int alert) {
	static const char *const names[] = {"none", "low", "empty"};
	return alert < 3 ? names[alert] : "?";
}
