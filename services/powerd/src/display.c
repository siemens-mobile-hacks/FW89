/* SPDX-License-Identifier: MIT */
/* The level shown while charging (core.h, doc/powerd.md "The level shown while charging"; D121
   amendment). Reporting only: nothing here feeds the gauge, the alerts or the charging. Pure. */
#include "core.h"

void shown_init(struct charge_display *d) {
	*d = (struct charge_display){.shown_m = -1, .volt_m = -1};
}

static int pct_m(int pct) {
	return (pct < 0 ? 0 : pct > 100 ? 100 : pct) * 1000;
}

/* Where the estimate may rise to: the rested L less the charge's own lift on the curve, and on
   the pulsed path below the cap, the duty's taper from 90 at the cap to 99 at "full". */
static int target(const struct display_in *in) {
	int t = in->l_pct;
	if (in->path == POWERD_PATH_PULSED && in->duty < CHARGE_DUTY_CAP) {
		int duty = in->duty < CHARGE_DUTY_FULL ? CHARGE_DUTY_FULL : in->duty;
		int taper = DISPLAY_TAPER_PCT + (CHARGE_DUTY_CAP - duty) *
		                                        (DISPLAY_MAX_PCT - DISPLAY_TAPER_PCT) /
		                                        (CHARGE_DUTY_CAP - CHARGE_DUTY_FULL);
		if (taper > t)
			t = taper;
	}
	return t > DISPLAY_MAX_PCT ? DISPLAY_MAX_PCT : t;
}

int shown_update(struct charge_display *d, const struct display_in *in, uint32_t now_ms) {
	int floor_m = pct_m(in->gauge_pct);
	uint32_t dt = d->shown_m < 0 ? 0 : now_ms - d->last_ms;
	d->last_ms = now_ms;
	if (!in->supplied) {
		/* No supply: the gauge, or the estimate held from the charge while the voltage still
		   supports it. Never rising. */
		int v = d->shown_m;
		if (v < 0 || !d->plugged_seen)
			v = floor_m;
		if (v > pct_m(in->volt_pct))
			v = pct_m(in->volt_pct);
		if (d->shown_m >= 0 && v > d->shown_m)
			v = d->shown_m;
		if (v < floor_m)
			v = floor_m;
		d->shown_m = v;
		d->volt_m = in->volt_pct >= 0 ? pct_m(in->volt_pct) : -1;
		d->plugged = false;
		return (d->shown_m + 500) / 1000;
	}
	if (!d->plugged) {
		/* Plug-in: the gauge's plug-in value, or the held estimate if higher and the voltage's
		   level before the plug supports it (a held 100 from a "full" doesn't outlive it). */
		d->plugged = d->plugged_seen = true;
		if (d->volt_m >= 0 && d->shown_m > d->volt_m)
			d->shown_m = d->volt_m;
		if (d->shown_m < floor_m)
			d->shown_m = floor_m;
		dt = 0;
	}
	if (in->state == POWERD_CHARGE_FULL) {
		d->shown_m = 100000;
	} else if (in->state == POWERD_CHARGE_ACTIVE) {
		int t = pct_m(target(in));
		if (dt > DISPLAY_DT_MAX_MS)
			dt = DISPLAY_DT_MAX_MS;
		int duty = in->path == POWERD_PATH_PULSED ? in->duty : 100;
		int step = (int)((uint64_t)dt * DISPLAY_RATE_M_PER_MIN * (unsigned)duty / 100u / 60000u);
		if (d->shown_m < t)
			d->shown_m = d->shown_m + step < t ? d->shown_m + step : t;
	}
	if (d->shown_m < floor_m)
		d->shown_m = floor_m;
	return (d->shown_m + 500) / 1000;
}
