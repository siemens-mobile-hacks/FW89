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

#define GAUGE_WINDOW 5    /* readings in the median */
#define GAUGE_SCALE  1024 /* the estimate's fixed point */
/* The estimate's time constant: the voltage is smoothed over minutes (doc/powerd.md). */
#define GAUGE_TAU_MS (120u * 1000u)
/* How long a change of load is learned, and how long a load must last to count as settled. */
#define GAUGE_LEARN_MS (120u * 1000u)
/* The largest offset taken as load rather than discharge. */
#define GAUGE_SAG_MAX_MV 300
/* The fastest fall of the capacity in points per minute: full to empty in 100 minutes. */
#define GAUGE_FALL_PER_MIN 1
/* A longer gap between readings counts as this long (a suspended thread, a wrapped clock). */
#define GAUGE_DT_MAX_MS (10u * 60u * 1000u)
/* How long the cut-off must hold before the battery counts as empty (rules in gauge_empty()). */
#define GAUGE_EMPTY_HOLD_MS (30u * 1000u)
/* The same for the floor, where waiting risks the cell and a brown-out during a flash write. */
#define GAUGE_FLOOR_HOLD_MS (10u * 1000u)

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
	int32_t avg;        /* the estimated unloaded voltage, smoothed, mV * GAUGE_SCALE */
	int capacity;       /* held: only falls without a charger; -1 before the first reading */
	int32_t capm;       /* the capacity * 1000, for the rate limit */
	bool charging;      /* the state of the last reading */
	bool loaded;        /* the load of the last reading */
	uint16_t last;      /* the last reading */
	uint16_t median;    /* the median of the window */
	int offset[2];      /* mV added to readings without load [0] and under load [1] */
	int ref;            /* the estimate when the learning began */
	bool learning;      /* an offset is being learned */
	bool start;         /* the learning is the start's */
	uint32_t learn_ms;  /* when the learning began */
	uint32_t change_ms; /* when the load last changed (or the first reading) */
	uint32_t last_ms;   /* the last reading's time */
	bool empty;         /* reached the cut-off without a charger: kept until the gauge restarts */
	bool low, floor;    /* the cut-off's and the floor's condition, held since low_ms, floor_ms */
	uint32_t low_ms, floor_ms;
};

void gauge_init(struct gauge *g, const struct power_battery_profile *p);
/* Forgets the readings and the held capacity (start, a faked value). */
void gauge_reset(struct gauge *g);
/*
 * One reading at now_ms, under load (the screen lit, playback) or not; FW89 can't measure the
 * current, so the estimate is anchored at the first reading, taken before the services start.
 * The median of the last GAUGE_WINDOW readings removes peaks; the class's offset is added to it.
 * The offsets are learned for GAUGE_LEARN_MS so that the estimate stays where it was:
 * - from the first reading, the drop as the services start and the screen lights (the start);
 * - after a change of load that ended a load of at least GAUGE_LEARN_MS (a settled battery): the
 *   drop under load, or the recovery without it, relative to the estimate before the change.
 * Shorter loads reuse the offsets already learned. Readings that fall after the learning are a
 * discharge. The estimate is smoothed with GAUGE_TAU_MS. Without a charger the capacity only
 * falls (fact 17), by at most GAUGE_FALL_PER_MIN, and is 0 once empty (fact 20); with a charger
 * it follows the voltage, without offsets. Plugging in or out restarts the gauge.
 */
void gauge_add(struct gauge *g, int mv, bool charging, bool loaded, uint32_t now_ms);
/* The estimated unloaded voltage. */
int gauge_mv(const struct gauge *g);
int gauge_percent(const struct gauge *g);
/*
 * Empty, without a charger (doc/powerd.md, "Battery gauge", step 6): for GAUGE_EMPTY_HOLD_MS
 * either the median reading without load at or below the cut-off (fact 19's idle test), or the
 * estimate at or below it once the held level has come down to 0; or for GAUGE_FLOOR_HOLD_MS the
 * median reading, at any load, at or below cutoff_floor_mv. Under load the reading alone doesn't
 * count above the floor: FW89's load drops it far more than the stock's loaded cut-off allows for.
 * Kept, as the stock keeps its empty state until charging starts (fact 20), until the gauge
 * restarts: the charger plugged in or out, a faked value.
 */
bool gauge_empty(const struct gauge *g);

/* --- Policy --------------------------------------------------------------------------------- */

#define POLICY_DIM_MS      5000u /* dimmed this long before the backlight goes off */
#define POLICY_LOW_PERCENT 10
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
	uint32_t low_at;  /* the last "Battery low", or when the level became low again without one */
	uint8_t bl_tries; /* failed backlight writes since the screen state changed */
	bool bl_retry;    /* set the backlight again at bl_retry_at */
	uint32_t bl_retry_at;
};

/*
 * A backlight write that failed for a reason that can pass (an I2C error or timeout) is tried
 * again this often, this far apart. A refusal that stays (-EPERM: the S75's boost without the
 * W2182, D46; -ENODEV: no display; -EINVAL) is not.
 */
#define POLICY_BACKLIGHT_TRIES    5
#define POLICY_BACKLIGHT_RETRY_MS 100u

/* What the caller has to do, as a bit mask. */
enum {
	POLICY_ACT_SCREEN = 1u << 0,      /* the screen state changed: set the backlight, publish */
	POLICY_ACT_AUTOLOCK = 1u << 1,    /* lock the keypad */
	POLICY_ACT_ALERT_LOW = 1u << 2,   /* show "Battery low" (also the repeats) */
	POLICY_ACT_ALERT_EMPTY = 1u << 3, /* show the battery-empty countdown */
	POLICY_ACT_LEVEL = 1u << 4,       /* the alert level changed: publish the battery */
	POLICY_ACT_SHUTDOWN = 1u << 5,    /* switch off now (battery empty) */
	POLICY_ACT_BACKLIGHT = 1u << 6,   /* set the backlight again: a write failed (no event) */
};

void policy_init(struct policy *p, const struct policy_cfg *cfg, uint32_t now);
/* A key, the charger plugged in or out, an alert: the screen lights and the timers restart. */
uint32_t policy_activity(struct policy *p, uint32_t now);
/* The screen off now, as the timeout does (END held on the idle screen); the next key lights it.
 * The keypad lock's timer goes on. */
uint32_t policy_screen_off(struct policy *p);
/* New settings; the timers restart. */
uint32_t policy_configure(struct policy *p, const struct policy_cfg *cfg, uint32_t now);
/* Inhibit: no timeouts (the screen stays as it is); ending it counts as activity. */
uint32_t policy_inhibit(struct policy *p, bool on, uint32_t now);
uint32_t policy_tick(struct policy *p, uint32_t now);
/* A new battery state; empty_mv: at or below the cut-off, the only "empty" whatever the level
 * (doc/hw/battery.md facts 19-21). */
uint32_t policy_battery(struct policy *p, int percent, bool empty_mv, bool charging, uint32_t now);
/* Update the previous published battery state. Negative raw means the ADC read failed. */
uint32_t policy_sample(struct policy *p, struct gauge *g, struct powerd_battery *b, int raw,
        enum power_charger charger, bool loaded, uint32_t now);
/* Milliseconds until policy_tick() has something to do; UINT32_MAX for nothing. */
uint32_t policy_wait_ms(const struct policy *p, uint32_t now);
/* The backlight level for the current screen state. */
unsigned int policy_level(const struct policy *p);
/*
 * The result of setting the backlight to policy_level(): fresh for a POLICY_ACT_SCREEN, false for
 * a POLICY_ACT_BACKLIGHT retry. Schedules the next retry. True if ret is a failure worth a log
 * line.
 */
bool policy_backlight_result(struct policy *p, int ret, bool fresh, uint32_t now);

/*
 * The start mode (doc/hw/charging.md facts 23, 25): started by the charger alone -> charge-only;
 * otherwise a battery at or below start_min_mv starts charge-only with a charger and switches
 * off without one (-1). An implausible reading never switches off.
 */
int policy_start_mode(enum power_start reason, bool charger, int mv, int start_min_mv);

const char *policy_screen_name(unsigned int state);
const char *policy_alert_name(unsigned int alert);
