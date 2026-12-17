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

enum gauge_supply { GAUGE_BATTERY, GAUGE_SUPPLIED, GAUGE_FAULT };

struct gauge {
	struct power_battery_profile prof;
	uint16_t win[GAUGE_WINDOW];
	unsigned int n, at;
	int32_t avg;        /* the estimated unloaded voltage, smoothed, mV * GAUGE_SCALE */
	int capacity;       /* held: only falls without a charger; -1 before the first reading */
	int32_t capm;       /* the capacity * 1000, for the rate limit */
	enum gauge_supply supply;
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
 * it follows the voltage, without offsets. A fault uses the filtered voltage without
 * load compensation or the fall limit, retaining the discharge cut-offs. Plugging in or out restarts the gauge.
 */
void gauge_add(struct gauge *g, int mv, enum gauge_supply supply, bool loaded, uint32_t now_ms);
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
#define POLICY_FADE_MS      28u /* one PWM count, display.md fact 35 */

struct policy_cfg {
	uint8_t brightness;    /* 1 .. 5 */
	uint32_t backlight_ms; /* > 0 */
	uint32_t autolock_ms;  /* 0: never */
};

struct policy {
	struct policy_cfg cfg;
	uint32_t last_key;
	uint8_t screen; /* enum powerd_screen_state */
	uint8_t dim_pwm; /* remaining PWM counts while dim */
	bool fade_blocked; /* dim write refused or retries exhausted */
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
	POLICY_ACT_BACKLIGHT = 1u << 6,   /* fade step or retry (no screen event) */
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
/* Pass the current charge state in b->charge. Negative raw means the ADC read failed. */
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
 * Start mode (doc/hw/charging.md facts 23, 25, 26). A charger-only start or a
 * plausible battery reading at or below start_min_mv requires a connected charger.
 * In either case, enter charge-only with a charger and switch off (-1) without one.
 * All other starts enter normal mode.
 */
int policy_start_mode(enum power_start reason, bool charger, int mv, int start_min_mv);

const char *policy_screen_name(unsigned int state);
const char *policy_alert_name(unsigned int alert);

/* --- Charging supervision (doc/powerd.md, "Charging supervision") --------------------------- */

/*
 * The stock EL71v45's charging state machine (doc/hw/charging.md facts 28-48; D98): its check
 * interval, limits and regulator. Temperatures in 0.1 K, voltages in mV.
 */
#define CHARGE_TICK_MS        5000u /* 1083 ticks of 4.615 ms */
#define CHARGE_DEADLINE_TICKS 2160u /* 3 hours of checks while charging */
#define CHARGE_FULL_MV        4150  /* "already high": full without charging */
#define CHARGE_RESTART_MV     4000  /* full: charge again below this */
#define CHARGE_ON_MV          4100  /* stepped/on-off: more current below this ... */
#define CHARGE_OFF_MV         4200  /* ... less above this, kept in between */
#define CHARGE_GUARD_MV       4250  /* overvoltage: above this ... */
#define CHARGE_GUARD_COUNT    10    /* ... for more than this many checks */
#define CHARGE_TB_MIN_DK      2730  /* the battery window, open: 0 C ... */
#define CHARGE_TB_MAX_DK      3180  /* ... 45 C */
#define CHARGE_TB_HYST_DK     50    /* narrower on each side after a failed check */
#define CHARGE_START_DK       50    /* a start needs the battery this far below the top */
#define CHARGE_TB_OFFSET_DK   30    /* the battery is taken 3 K below the board (fact 33) */
#define CHARGE_BOARD_MAX_DK   3330  /* "system OK": the board at most 60 C ... */
#define CHARGE_Q_MIN          80    /* ... and the sampling health at least this (fact 42) */
#define CHARGE_Q_MAX          100
#define CHARGE_LOW_START_MV   3600  /* a start below this: full current, duty 100 */
#define CHARGE_CEIL_MA        1000  /* the row's and the profile's limit (facts 29, 37) */
#define CHARGE_WALL_MA        450   /* class 1's limit and step (fact 30) */
#define CHARGE_NO_LIMIT       0xFFFFu /* the ceiling outside the stepped path: code 5 */
#define CHARGE_PULSE_TARGET   4200  /* the pulsed path's target ... */
#define CHARGE_PULSE_TOP      4240  /* ... at most this */
#define CHARGE_DUTY_LOW       100   /* the duty at a start below CHARGE_LOW_START_MV ... */
#define CHARGE_DUTY_START     20    /* ... else */
#define CHARGE_DUTY_FULL      20    /* full at or below this */
#define CHARGE_DUTY_CAP       95    /* the most with the peak at CHARGE_ON_MV or above */
#define CHARGE_PULSE_ON_MS    97    /* 21 ticks of 4.615 ms on ... */
#define CHARGE_PULSE_BASE_MS  10000u /* ... then off for (this / duty - 100) ms in whole ticks */
#define CHARGE_PULSE_ROW_MS   100   /* the row's pulse length, P+0x40 (fact 55) */
#define CHARGE_OS_TICK_US     4615  /* the stock's OS tick, 60/13 ms */
/* FW89's own: how old a temperature may be (D98). */
#define CHARGE_TEMP_MAX_AGE_MS (2u * CHARGE_TICK_MS)

/* One check's inputs besides the battery readings. */
struct charge_in {
	bool temp_ok; /* a board temperature no older than CHARGE_TEMP_MAX_AGE_MS */
	int dk;       /* the board temperature, 0.1 K */
	bool busy;    /* the stock's layer-1 state 0x10 (fact 43): FW89 has a call (D98) */
	unsigned q;   /* the battery sampling's health, 0-100 (fact 42; charge_q) */
};

struct charge {
	uint8_t state;           /* enum powerd_charge_state */
	uint8_t reason;          /* enum powerd_charge_reason */
	uint8_t resume;          /* the state INHIBITED returns to */
	uint8_t path;            /* enum powerd_charge_path */
	bool present;            /* a supply is in */
	bool supported;          /* it is a wall charger (class 1); USB and car kit are refused */
	bool hyst;               /* the last battery temperature check failed */
	unsigned int guard;      /* consecutive checks above CHARGE_GUARD_MV */
	uint32_t ticks;          /* checks since the start */
	uint32_t deadline;       /* ticks allowed; stretched while paused or busy (fact 31) */
	int high, low;           /* readings since the last check; low < 0: none */
	int last_high, last_low; /* the last check's, corrected */
	int last_dk;             /* the last check's board temperature, -1 none */
	unsigned int current;    /* the regulator's current I, mA (CHARGE_NO_LIMIT: code 5) */
	unsigned int ceiling;    /* the regulator's ceiling */
	int duty;                /* the pulsed path's duty, 0-100 */
	uint32_t pulse_t0;       /* the pulsed path: when the current period began (ms) */
	unsigned int request;    /* mA asked for now (the pulse included) */
	unsigned int samples;    /* readings since the last check */
	unsigned int in_pulse;   /* of them, taken while a pulse's current was asked for */
	uint32_t rest_min;       /* of them, the shortest time since a pulse's end, ms */
	uint32_t low_rest;       /* the lowest reading's time since a pulse's end, ms */
	struct charge_step {     /* the last check's regulator inputs and result, for diagnostics */
		unsigned int samples, in_pulse, q;
		uint32_t rest_min; /* CHARGE_REST_NONE: no pulse before any reading */
		uint32_t low_rest; /* the same for the reading that gave L */
		int target, e;           /* the pulsed path's; 0 on the others */
		int duty_before, duty_after;
	} step;
};

void charge_init(struct charge *c);
/*
 * The supply came, changed or went (enum power_charger); going clears everything, faults
 * included. A USB supply, or any supply when !allowed (power_charge_supported()), is refused:
 * INHIBITED, reason UNSUPPORTED. True on a change.
 */
bool charge_present(struct charge *c, int charger, bool allowed);
/* A battery reading (mV), between checks; mv < 0 a failed one. Counted as taken during a pulse
   when c->request is non-zero; rest_ms is the time since the last pulse ended (CHARGE_REST_NONE:
   none). */
#define CHARGE_REST_NONE UINT32_MAX
void charge_reading(struct charge *c, int mv, uint32_t rest_ms);
/* A reading for H only (the pulsed path's 2 s readings, D99). */
void charge_peak(struct charge *c, int mv);
/* The sampling's health: +1 per good reading, -1 per failed one, in 0-100. */
unsigned charge_q(unsigned q, bool ok);
/* Stops charging until the supply is taken out (FAULT, reason). True on a change. */
bool charge_fault(struct charge *c, uint8_t reason);
/* PMIC events (POWER_CHARGER_EVT_*): the faults stop charging at once. True on a change. */
bool charge_events(struct charge *c, uint32_t events);
/* The check every CHARGE_TICK_MS while a supply is in. True on a change of state, reason,
   path or regulator current. */
bool charge_tick(struct charge *c, const struct charge_in *in, uint32_t now_ms);
/* The request at now_ms: the pulsed path switches between the ceiling and 0. */
unsigned int charge_output(struct charge *c, uint32_t now_ms);
/* The pulsed path's off period at a duty, ms; 0: no off period, the current stays on (duty 96
   and above, fact 55). */
uint32_t charge_off_ms(int duty);
/* The pulsed path with a current and no off period: the readings give L as well (fact 55). */
bool charge_continuous(const struct charge *c);
/* ms until the request may change by itself (a pulse edge); UINT32_MAX none. */
uint32_t charge_next_ms(const struct charge *c, uint32_t now_ms);
const char *charge_state_name(unsigned int state);
const char *charge_reason_name(unsigned int reason);
const char *charge_path_name(unsigned int path);
