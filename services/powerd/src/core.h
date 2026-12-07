/* SPDX-License-Identifier: MIT */
/*
 * powerd's pure parts, the same on the phone and in the host tests (test/host/powerd): the
 * battery gauge (doc/hw/battery.md facts 15-19) and the policy's timers and alerts. Times are
 * milliseconds of a monotonic clock that may wrap.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/power.h>
#include <powerd/powerd.h>

/* --- Gauge ---------------------------------------------------------------------------------- */

#define GAUGE_WINDOW 5 /* readings in the median */

/* Used capacity in per mille at mv, linear between the curve's points, clamped at its ends. */
int gauge_used(const struct power_battery_profile *p, int mv);
/* The stock's capacity (fact 17): 100 - 100 * used(mv) / used(cut-off), 0 .. 100. */
int gauge_capacity(const struct power_battery_profile *p, int mv);
/* The stock's shown level (fact 18): 0-50 -> 0-60 %, 50-80 -> 60-90 %, 80-100 -> 90-100 %. */
int gauge_shown(int capacity);

struct gauge {
	struct power_battery_profile prof;
	uint16_t win[GAUGE_WINDOW];
	unsigned int n, at;
	int32_t avg16; /* the filtered voltage, mV * 16 */
	int capacity;  /* held: only falls without a charger; -1 before the first reading */
	bool charging; /* the state of the last reading */
	uint16_t last; /* the last reading */
};

void gauge_init(struct gauge *g, const struct power_battery_profile *p);
/* Forgets the readings and the held capacity (start, a faked value). */
void gauge_reset(struct gauge *g);
/*
 * One reading: the median of the last GAUGE_WINDOW readings, then a running average (1/4 of the
 * difference per reading). Without a charger the capacity only falls (fact 17); with one it
 * follows the voltage. Plugging in or out restarts the filter, as the voltage jumps.
 */
void gauge_add(struct gauge *g, int mv, bool charging);
int gauge_mv(const struct gauge *g);
int gauge_percent(const struct gauge *g);
/* At or below the cut-off: the battery is empty (fact 19). */
bool gauge_empty(const struct gauge *g);

/* --- Policy --------------------------------------------------------------------------------- */

#define POLICY_DIM_MS        5000u /* dimmed this long before the backlight goes off */
#define POLICY_LOW_PERCENT   10
#define POLICY_EMPTY_PERCENT 3
/* While the level stays low, "Battery low" again this often (FW89's choice; not a stock fact). */
#define POLICY_LOW_REPEAT_MS (5u * 60u * 1000u)
/* After the battery-empty alert powerd switches off by itself if nothing else did. */
#define POLICY_EMPTY_GRACE_MS ((POWERD_EMPTY_COUNTDOWN_S + 5u) * 1000u)
/* A reading below this is taken as a broken measurement, not as an empty battery. */
#define POLICY_PLAUSIBLE_MV 2500
#define POLICY_DIM_LEVEL    1

struct policy_cfg {
	uint8_t brightness;    /* 1 .. 5 */
	uint32_t backlight_ms; /* > 0 */
	uint32_t autolock_ms;  /* 0: never */
};

struct policy {
	struct policy_cfg cfg;
	uint32_t last_key;
	uint8_t screen; /* enum powerd_screen_state */
	bool lock_sent;
	bool inhibit;
	bool charge_mode; /* no keypad lock on the charging screen */
	uint8_t alert;    /* enum powerd_alert_id */
	bool low_shown;
	bool empty_due; /* the empty grace is running */
	bool shutdown_sent;
	uint32_t empty_at;
	uint32_t low_at; /* the last "Battery low", or when the level became low again without one */
};

/* What the caller has to do, as a bit mask. */
enum {
	POLICY_ACT_SCREEN = 1u << 0,      /* the screen state changed: set the backlight, publish */
	POLICY_ACT_AUTOLOCK = 1u << 1,    /* lock the keypad */
	POLICY_ACT_ALERT_LOW = 1u << 2,   /* show "Battery low" (also the repeats) */
	POLICY_ACT_ALERT_EMPTY = 1u << 3, /* show the battery-empty countdown */
	POLICY_ACT_LEVEL = 1u << 4,       /* the alert level changed: publish the battery */
	POLICY_ACT_SHUTDOWN = 1u << 5,    /* switch off now (battery empty) */
};

void policy_init(struct policy *p, const struct policy_cfg *cfg, uint32_t now);
/* A key, the charger plugged in or out, an alert: the screen lights and the timers restart. */
uint32_t policy_activity(struct policy *p, uint32_t now);
/* New settings; the timers restart. */
uint32_t policy_configure(struct policy *p, const struct policy_cfg *cfg, uint32_t now);
/* Inhibit: no timeouts (the screen stays as it is); ending it counts as activity. */
uint32_t policy_inhibit(struct policy *p, bool on, uint32_t now);
uint32_t policy_tick(struct policy *p, uint32_t now);
/* A new battery state; empty_mv: at or below the cut-off. */
uint32_t policy_battery(struct policy *p, int percent, bool empty_mv, bool charging, uint32_t now);
/* Milliseconds until policy_tick() has something to do; UINT32_MAX for nothing. */
uint32_t policy_wait_ms(const struct policy *p, uint32_t now);
/* The backlight level for the current screen state. */
unsigned int policy_level(const struct policy *p);

/*
 * The start mode (doc/hw/charging.md facts 23, 25): started by the charger alone -> charge-only;
 * otherwise a battery at or below start_min_mv starts charge-only with a charger and switches
 * off without one (-1). An implausible reading never switches off.
 */
int policy_start_mode(enum power_start reason, bool charger, int mv, int start_min_mv);

const char *policy_screen_name(unsigned int state);
const char *policy_alert_name(unsigned int alert);
