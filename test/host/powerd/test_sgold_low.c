/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' low and empty tests, with the alert policy (doc/powerd.md, "SGOLD battery
 * protection"): a reading every 2 s of simulated time. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "core.h"
#include "panel_rest.h"
#include "sgold_gauge.h"
#include "sgold_low.h"

static struct sgold_low low;
static struct policy pol;
static uint32_t now;
static unsigned int lows, empties, offs;

static void start(void) {
	struct policy_cfg cfg = {.brightness = 3, .backlight_ms = 15000};
	memset(&low, 0, sizeof(low));
	now = 1000;
	policy_init(&pol, &cfg, now);
	lows = empties = offs = 0;
}

static void count(uint32_t act) {
	lows += (act & POLICY_ACT_ALERT_LOW) != 0;
	empties += (act & POLICY_ACT_ALERT_EMPTY) != 0;
	offs += (act & POLICY_ACT_SHUTDOWN) != 0;
}

static void run(int mv, bool loaded, bool supplied, unsigned int seconds) {
	for (unsigned int t = 0; t < seconds; t += 2) {
		now += 2000;
		sgold_low_add(&low, mv, loaded, supplied, now);
		count(policy_battery(&pol, sgold_low_level(&low), low.empty, supplied, now));
		count(policy_tick(&pol, now));
	}
}

/* The panel's reduced mode: after the phone's time in the dark on the idle screen, back at once. */
static void panel_refresh(void) {
	struct panel_refresh last = {0};
	assert(!panel_refresh_due(&last, 2999, 100) && !panel_refresh_due(&last, 2999, 3000));
	assert(panel_refresh_due(&last, 2999, 3099) && !panel_refresh_due(&last, 2999, 6097));
	assert(panel_refresh_due(&last, 2999, 6098));
	last = (struct panel_refresh){0};
	/* across the clock's wrap */
	assert(!panel_refresh_due(&last, 2999, UINT32_MAX - 1000) && !panel_refresh_due(&last, 2999, 1000));
	assert(panel_refresh_due(&last, 2999, 2000));
	last = (struct panel_refresh){0};
	assert(!panel_refresh_due(&last, 0, 1) && !panel_refresh_due(&last, 0, 100000));
}

static void panel_rest(void) {
	struct panel_rest r = {0};
	const uint32_t t = UINT32_MAX - 10000u; /* across the clock's wrap */

	assert(!panel_rest_step(&r, false, 29997, t) && !panel_rest_step(&r, true, 29997, t));
	assert(!panel_rest_step(&r, true, 29997, t + 29996) && !r.reduced);
	assert(panel_rest_step(&r, true, 29997, t + 29997) && r.reduced);
	assert(!panel_rest_step(&r, true, 29997, t + 60000));
	assert(panel_rest_step(&r, false, 29997, t + 60001) && !r.reduced);
	/* The time starts again. */
	assert(!panel_rest_step(&r, true, 29997, t + 60002) && !panel_rest_step(&r, true, 29997, t + 89998));
	assert(!panel_rest_step(&r, false, 29997, t + 90001));
	/* The C65, C6V and SL65: at once. */
	assert(panel_rest_step(&r, true, 0, t) && r.reduced);
	assert(panel_rest_step(&r, false, 0, t) && !r.reduced);
}

static void discharge(void) {
	struct sgold_discharge d = {0};
	/* The SL65's 33 mV swing crosses two steps of the voltage table. */
	assert(sgold_discharge_percent(&d, 3899, 0, false) == 75);
	assert(sgold_discharge_percent(&d, 3899, 3899, false) == 75);
	assert(sgold_discharge_percent(&d, 3866, 0, true) == 75);
	assert(sgold_discharge_percent(&d, 3866, 3866, true) == 75);
	assert(d.sag_mv == 33);
	assert(sgold_discharge_percent(&d, 3910, 3910, true) == 75);
	/* A steady load cannot hide further discharge. */
	assert(sgold_discharge_percent(&d, 3830, 3830, true) == 65);
	assert(sgold_discharge_percent(&d, 3863, 3863, false) == 65);
	assert(!d.sag_mv);
	/* The 3874 mV boundary needs a sustained move beyond the noise band in either direction. */
	assert(sgold_discharge_percent(&d, 3877, 3877, false) == 65);
	assert(sgold_discharge_percent(&d, 3881, 3881, false) == 70);
	assert(sgold_discharge_percent(&d, 3871, 3871, false) == 70);
	assert(sgold_discharge_percent(&d, 3866, 3866, false) == 65);
	assert(sgold_discharge_percent(&d, 3760, 3760, true) < 65);
	assert(d.sag_mv == 60);
	assert(sgold_discharge_percent(&d, 3680, 3680, true) == 15);
	assert(sgold_discharge_percent(&d, 3650, 3650, true) <= 10);
	/* Without a rested reading, a lit start has no offset. */
	d = (struct sgold_discharge){0};
	assert(sgold_discharge_percent(&d, 3866, 3866, true) == 65);
	assert(!d.sag_mv);
}

int main(void) {
	discharge();
	/* A good battery, and single bad readings. */
	start();
	run(3900, true, false, 60);
	run(3000, true, false, 2);
	run(0, true, false, 2);
	run(3900, false, false, 60);
	assert(!lows && !empties && !offs);

	/* Low: once, again after 5 minutes, and not again for a level that wavers at the limit. */
	run(3670, true, false, 20);
	assert(lows == 1 && pol.alert == POWERD_ALERT_LOW);
	for (int i = 0; i < 8; i++) {
		run(3680, true, false, 14);
		run(3670, true, false, 14);
	}
	assert(lows == 1);
	run(3660, true, false, 120);
	assert(lows == 2);
	now += POLICY_LOW_REPEAT_MS;
	count(policy_tick(&pol, now));
	assert(lows == 2 && !empties && !offs);
	run(3720, false, false, 20);
	run(3660, false, false, 20);
	assert(lows == 3);
	now += POLICY_LOW_REPEAT_MS;
	count(policy_tick(&pol, now));
	assert(lows == 4);
	/* A charging supply ends it. */
	run(3700, true, true, 4);
	assert(pol.alert == POWERD_ALERT_NONE);

	/* The cut-off counts without load only. */
	start();
	run(3440, true, false, 200);
	assert(lows >= 1 && !empties);
	run(3440, false, false, 36);
	assert(!empties);
	run(3440, false, false, 8);
	assert(empties == 1 && !offs);
	/* Empty stays empty when the voltage recovers; powerd switches off after the grace. */
	run(3600, false, false, POLICY_EMPTY_GRACE_MS / 1000 + 4);
	assert(empties == 1 && offs == 1);

	/* A charger in time cancels the switch-off. */
	start();
	run(3440, false, false, 50);
	assert(empties == 1);
	run(3700, false, true, 200);
	assert(!offs && pol.alert == POWERD_ALERT_NONE);

	/* The floor counts under load, after 10 s; a short drop doesn't. */
	start();
	run(3600, true, false, 20);
	run(3100, true, false, 8);
	run(3600, true, false, 20);
	assert(!empties);
	run(3180, true, false, 22);
	assert(empties == 1);

	/* The load changing all the time doesn't keep the phone on below the floor for long. */
	start();
	for (int i = 0; i < 6; i++)
		run(3150, i & 1, false, 12);
	assert(empties == 1);

	panel_rest();
	panel_refresh();
	return 0;
}
