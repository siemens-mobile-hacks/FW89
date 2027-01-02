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
/* The estimate's average, the stock's class average without load (doc/hw/battery.md fact 38): a
   ring of GAUGE_RING entries, each the average plus the reading's difference, which is clamped to
   -FALL_MAX..+RISE_MAX and beyond -FALL_KNEE or +RISE_KNEE counts FALL_PCT or RISE_PCT %. */
#define GAUGE_RING         10
#define GAUGE_TICK_MS      5000u /* the stock gauge's tick (fact 40): one entry per tick */
#define GAUGE_FALL_MAX_MV  100
#define GAUGE_FALL_KNEE_MV 10
#define GAUGE_FALL_PCT     10
#define GAUGE_RISE_MAX_MV  50
#define GAUGE_RISE_KNEE_MV 20
#define GAUGE_RISE_PCT     20
/* How long a change of load is learned, and how long a load must last to count as settled. */
#define GAUGE_LEARN_MS (120u * 1000u)
/* How long without load before the readings count as the rested voltage (doc/powerd.md). */
#define GAUGE_RELAX_MS (60u * 1000u)
/* A change of the median by this much within GAUGE_WINDOW readings of one load is a load that
   started or ended (the camera, the CPU's clock), not discharge. */
#define GAUGE_STEP_MV 30
/* The largest offset taken as load rather than discharge. */
#define GAUGE_SAG_MAX_MV 300
/* How long the cut-off must hold before the battery counts as empty (rules in gauge_empty()). */
#define GAUGE_EMPTY_HOLD_MS (30u * 1000u)
/* The same for the floor, where waiting risks the cell and a brown-out during a flash write. */
#define GAUGE_FLOOR_HOLD_MS (10u * 1000u)
/* The measurement period, 5 s at or below GAUGE_FAST_CAP (doc/hw/battery.md facts 22, 40); with
   a charger (facts 42-44) the least capacity at plug-in and the mV added for its measurement; the
   capacity below which "charging" puts back the plug-in capacity. */
#define GAUGE_MEASURE_MS      60000u
#define GAUGE_MEASURE_FAST_MS 5000u
#define GAUGE_FAST_CAP        10
#define GAUGE_PLUG_MIN_CAP    7
#define GAUGE_PLUG_MV         30
#define GAUGE_PLUG_KEEP_CAP   80
#define GAUGE_PLUG_RISE_MS    60000u /* charging: the plug-in capacity + 1, up to GAUGE_PLUG_KEEP_CAP */
#define GAUGE_PLUG_RISES      79     /* at most so often in one charge */
#define GAUGE_PLUG_NEAR_CAP   81     /* near the pulsed path's target */

/* Used capacity in per mille at mv, linear between the curve's points, clamped at its ends. */
int gauge_used(const struct power_battery_profile *p, int mv);
/* The stock's capacity (fact 17): 100 - 100 * used(mv) / used(cut-off), 0 .. 100. */
int gauge_capacity(const struct power_battery_profile *p, int mv);
/* The stock's shown level (fact 18): 0-50 -> 0-60 %, 50-80 -> 60-90 %, 80-100 -> 90-100 %. */
int gauge_shown(int capacity);

enum gauge_supply {
	GAUGE_BATTERY,
	GAUGE_SUPPLIED,
	GAUGE_FAULT
};

struct gauge {
	struct power_battery_profile prof;
	uint16_t win[GAUGE_WINDOW];
	uint16_t meds[GAUGE_WINDOW]; /* the median after each reading in win */
	unsigned int n, at;
	uint16_t ring[GAUGE_RING]; /* the average's entries (fact 38) */
	unsigned int ring_at;
	uint32_t tick_ms; /* time since the last entry */
	int avg;          /* the estimated unloaded voltage, averaged, mV */
	int capacity;     /* held: only falls but at full (facts 41, 43); -1 before a reading */
	enum gauge_supply supply;
	bool loaded;         /* the load of the last reading */
	uint16_t last;       /* the last reading */
	uint16_t median;     /* the median of the window */
	int offset[2];       /* mV added to readings without load [0] and under load [1] */
	int ref;             /* the rested voltage the learning holds the estimate at */
	bool learning;       /* an offset is being learned */
	bool start;          /* the learning is the start's */
	bool via_load;       /* the learning's ref or readings were under load */
	uint32_t learn_ms;   /* when the learning began */
	uint32_t change_ms;  /* when the load last changed (or the first reading) */
	unsigned int steady; /* readings since then */
	uint32_t last_ms;    /* the last reading's time */
	bool empty;          /* reached the cut-off without a charger: kept until the gauge restarts */
	bool low, floor;     /* the cut-off's and the floor's condition, held since low_ms, floor_ms */
	uint32_t low_ms, floor_ms;
	bool plugged;   /* the charger rules apply (supply not GAUGE_BATTERY) */
	bool seeding;   /* a fresh start's first GAUGE_WINDOW readings: a low first one is replaced */
	int32_t saved;  /* gauge_restore()'s, for the start's readings */
	int plugin;     /* the capacity at plug-in, rising while charging (facts 42, 43) */
	uint32_t rise_ms; /* charging since its last rise */
	unsigned rises;
	uint8_t status; /* the last charging status (charge_status), 2 after a plug */
	uint32_t measure_ms; /* time since the last measurement */
};

void gauge_init(struct gauge *g, const struct power_battery_profile *p);
/* Forgets the readings and the held capacity (start, a faked value). A charger plugged in or out
   keeps the capacity instead (gauge_add). */
void gauge_reset(struct gauge *g);
/*
 * One reading at now_ms, under load (the screen lit, playback) or not; FW89 can't measure the
 * current, so the estimate is anchored at the first reading, taken before the services start.
 * The median of the last GAUGE_WINDOW readings, of this load only, removes peaks; the class's
 * offset is added to it.
 * While an offset is learned (GAUGE_LEARN_MS) the estimate holds at the rested voltage before it,
 * and the offset kept is the drop at the learning's end, not the largest one:
 * - from the first reading, the drop as the services start and the screen lights (the start);
 * - after a change of load that ended a load of at least GAUGE_LEARN_MS (a settled battery);
 * - after a step of GAUGE_STEP_MV in the median within one class (a load that started or ended).
 * Readings without load for GAUGE_RELAX_MS are the rested voltage, as the first one was: the
 * learning then ends with no offset without load, and the offset under load is corrected by
 * what that one held (a learned drop that was partly discharge). Shorter loads reuse the offsets
 * already learned; slower falls are discharge. The estimate goes through the stock's average
 * (fact 38). Without a charger a measurement every GAUGE_MEASURE_MS (GAUGE_MEASURE_FAST_MS at
 * GAUGE_FAST_CAP or less; fact 40) only lowers the capacity (fact 17), 0 once empty (fact 20).
 * With a charger (SUPPLIED or FAULT) mv is the AMC cycle's L, the estimate follows it without
 * offsets and only
 * gauge_charge_tick() changes the capacity; a FAULT keeps the empty test. Plugging in applies the
 * stock's charger-in rules (fact 42), unplugging keeps the capacity (fact 44); both restart the
 * readings.
 */
void gauge_add(struct gauge *g, int mv, enum gauge_supply supply, bool loaded, uint32_t now_ms);
/*
 * The state kept across a restart (doc/hw/battery.md fact 47), as one int32_t: gauge_pack() gives it, 0
 * without a reading. gauge_restore(), before the first reading: that reading then starts the gauge at the
 * kept capacity, if the voltage's level moved by -GAUGE_KEEP_FALL to GAUGE_KEEP_RISE points since, or a
 * charger was in when it was saved; the reading can lower it, as any measurement. Else the voltage alone
 * decides. A gauge_reset() forgets it. gauge_save_step() changes when the level shown passes a step of
 * ten: the stock's time to save.
 */
#define GAUGE_KEEP_FALL 33
#define GAUGE_KEEP_RISE 25
int32_t gauge_pack(const struct gauge *g);
void gauge_restore(struct gauge *g, int32_t packed);
int gauge_save_step(const struct gauge *g);
/*
 * The adaptive cut-offs (src/cutoff.c; doc/hw/battery.md facts 48-51). Two cut-offs within the board's
 * limits: the loaded one, from the drop that transmit bursts make, and from it and the battery's
 * temperature the idle one, which the gauge takes as its empty voltage.
 */
#define CUTOFF_BURSTS_MIN 11u /* fewer say nothing */
/* c when it is within the profile's limits, else the board's defaults. */
struct power_battery_cutoffs cutoff_start(
        const struct power_battery_profile *p, struct power_battery_cutoffs c);
/* The drop in mV from between the bursts to the lowest of them, sent at power control level pcl in
   band (0 900, 1 1800, 2 1900, 3 850). */
struct cutoff_drop {
	int mv;
	uint8_t band, pcl;
};
/* One step, at dk (0.1 K). */
struct power_battery_cutoffs cutoff_learn(const struct power_battery_profile *p,
        struct power_battery_cutoffs now, const struct cutoff_drop *drop, int dk);
/*
 * The session's last drops and temperatures. The middle one of three counts, so that one wrong
 * reading moves nothing, also when it is the last of a call: the stock goes on with the last drop,
 * and so does cutoff_follow().
 */
#define CUTOFF_LAST 3u
struct cutoff_follow {
	struct cutoff_drop drop[CUTOFF_LAST];
	int dk[CUTOFF_LAST];
	unsigned int drops, temps;
};
void cutoff_drop_add(struct cutoff_follow *f, struct cutoff_drop drop);
/* The stock's step at every tick of 5 s (fact 48), in a call or not: true when c took one, false
   before the session's first CUTOFF_LAST drops. used, if not NULL: the drop it took. */
bool cutoff_follow(struct cutoff_follow *f, const struct power_battery_profile *p,
        struct power_battery_cutoffs *c, int dk, struct cutoff_drop *used);
/* As one int32_t for the next start, and back. */
int32_t cutoff_pack(struct power_battery_cutoffs c);
struct power_battery_cutoffs cutoff_unpack(int32_t v);
/*
 * The stock's 5 s tick with a charger (facts 40, 43), status from charge_status(): full after a
 * lower status sets 100, as does charging after full; charging after a fault, a pause or full makes the
 * capacity the plug-in one. Charging raises the plug-in one, by 1 each GAUGE_PLUG_RISE_MS to
 * GAUGE_PLUG_KEEP_CAP, and with near (charge_near_target()) to GAUGE_PLUG_NEAR_CAP, and puts a capacity
 * below GAUGE_PLUG_KEEP_CAP to it; then, except while full, a measurement every
 * GAUGE_MEASURE_MS (GAUGE_MEASURE_FAST_MS at GAUGE_FAST_CAP or less) that only lowers it.
 */
void gauge_charge_tick(struct gauge *g, unsigned status, bool near, uint32_t dt_ms);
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
/* Empty from here on, as after the holds. */
void gauge_set_empty(struct gauge *g);
/* A fresh start's first readings: no low alert yet (the level isn't settled). */
bool gauge_seeding(const struct gauge *g);

/* The automatic diagnostic (doc/powerd.md, "Battery gauge"): the level shown and the level of the
   median reading, without an offset, more than GAUGE_DIAG_PCT apart; at most once every
   GAUGE_DIAG_MS. */
#define GAUGE_DIAG_PCT 20
#define GAUGE_DIAG_MS  (10u * 60u * 1000u)
struct gauge_diag {
	bool said;
	uint32_t at;
};
bool gauge_diag_due(struct gauge_diag *d, int shown, int volt, uint32_t now_ms);

/* --- Policy --------------------------------------------------------------------------------- */

#define POLICY_DIM_MS      5000u /* dimmed this long before the backlight goes off */
#define POLICY_LOW_PERCENT 10
/* While the level stays low, "Battery low" again this often (FW89's choice; not a stock fact). */
#define POLICY_LOW_REPEAT_MS (5u * 60u * 1000u)
/* The battery collapses under the transmitter (doc/hw/battery.md fact 46): the lowest reading in a
   burst at or below the one, the highest between bursts below the other. That is of the last
   POLICY_RESTED readings, the stock's cycle of 30 s; closer than POLICY_RESTED_MS they count as
   one. */
#define POLICY_COLLAPSE_LOW_MV  3050
#define POLICY_COLLAPSE_HIGH_MV 3510
#define POLICY_RESTED           6u
#define POLICY_RESTED_MS        4000u
/* What a switch-off gives the network to answer the detach. The usual 5 s are the stock's. An empty
   battery gets less: every burst until then may be the one it collapses in, and the files aren't
   saved yet. In a call the detach goes out on the open channel at once and the answer takes well
   under a second, from the idle state about two. */
#define POLICY_DETACH_MS       5000u
#define POLICY_DETACH_EMPTY_MS 2000u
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
	uint8_t screen;    /* enum powerd_screen_state */
	uint8_t dim_pwm;   /* remaining PWM counts while dim */
	bool fade_blocked; /* write refused or retries exhausted: no fade, and a key tries again */
	bool lock_sent;
	bool off_due; /* the screen goes off at off_at (policy_screen_off_at) */
	uint32_t off_at;
	bool inhibit;
	bool charge_mode; /* no keypad lock in charge-only and alarm mode */
	uint8_t alert;    /* enum powerd_alert_id */
	uint8_t low_warnings; /* 0 before the first warning, 1 while a reminder is due, 2 after it */
	bool empty_due; /* the empty grace is running */
	bool shutdown_sent;
	uint32_t empty_at;
	uint32_t low_at;  /* the last "Battery low", or when the level became low again without one */
	uint8_t bl_tries; /* failed backlight writes since the screen state changed */
	bool bl_retry;    /* set the backlight again at bl_retry_at */
	uint32_t bl_retry_at;
	uint16_t rested[POLICY_RESTED]; /* the readings between bursts, the newest at rested_n - 1 */
	unsigned int rested_n;
	uint32_t rested_at;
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
	POLICY_ACT_ALERT_LOW = 1u << 2,   /* show "Battery low" */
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
/* The same DELAY_MS from now (the keypad was locked), unless activity comes first; 0 is now. */
uint32_t policy_screen_off_in(struct policy *p, uint32_t delay_ms, uint32_t now);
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
/* A reading taken between bursts, or with none sent. A charging supply forgets them all. */
void policy_rested(struct policy *p, int mv, uint32_t now);
void policy_rested_forget(struct policy *p);
/* The highest of the last POLICY_RESTED, -1 with fewer. */
int policy_rested_high(const struct policy *p);
/*
 * After policy_sample() with a reading taken between bursts: low, the lowest of the bursts'
 * readings since the last call, and high, policy_rested_high(). A collapse switches the phone off
 * at once, without the countdown: the battery wouldn't bear a flash write under a burst. Never with
 * a supply that powers the phone. b and the gauge then say empty.
 */
uint32_t policy_collapse(
        struct policy *p, struct gauge *g, struct powerd_battery *b, int low, int high);
/* The time for the detach at a switch-off. */
uint32_t policy_detach_ms(const struct powerd_battery *b);
/* Whether the gauge reads the AMC cycle's L (doc/hw/battery.md fact 40): only while the supply
 * powers the phone. Else a reading of its own each time, as on the battery: a cycle of a supply
 * that gives nothing takes 30 s, and its lowest sample, read again and again, would pass the
 * empty test's hold on its own. */
bool policy_reads_cycle(enum power_charger charger, uint8_t state, uint8_t reason);
/* Whether the battery's level lets an update start (POWERD_UPDATE_PERCENT). */
bool policy_update_allowed(const struct powerd_battery *b);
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

/* The start reason powerd acts on. offline: the last session asked for charge-only mode. restart:
 * it ended in a restart, so a supply that is in, or an alarm that fired meanwhile, didn't start the
 * phone; the voltage still decides. */
enum power_start policy_start_reason(enum power_start reason, bool offline, bool restart);
/*
 * Start mode (doc/hw/charging.md facts 23, 25, 26). A charger-only start or a
 * plausible battery reading at or below start_min_mv requires a connected charger.
 * In either case, enter charge-only with a charger and switch off (-1) without one.
 * An alarm's start enters alarm mode, all other starts normal mode.
 */
int policy_start_mode(enum power_start reason, bool charger, int mv, int start_min_mv);
/* start_min_mv for that reason. An alarm doesn't start a phone on an empty battery: it would ring, go
   off empty and start again for the snooze. */
int policy_start_min(enum power_start reason, int start_min_mv, int empty_mv);

const char *policy_mode_name(int mode); /* below 0: "off" */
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
#define CHARGE_LOW_START_MV   3600    /* a start below this: full current, duty 100 */
#define CHARGE_CEIL_MA        1000    /* the row's and the profile's limit (facts 29, 37) */
#define CHARGE_WALL_MA        450     /* class 1's limit and step (fact 30) */
#define CHARGE_USB_MA         400     /* class 2's limit ... */
#define CHARGE_USB_STEP_MA    100     /* ... and step: always the stepped path, without pulses */
#define CHARGE_NO_LIMIT       0xFFFFu /* the ceiling outside the stepped path: code 5 */
#define CHARGE_PULSE_TARGET   4200    /* the pulsed path's target ... */
#define CHARGE_PULSE_TOP      4240    /* ... at most this */
#define CHARGE_DUTY_LOW       100     /* the duty at a start below CHARGE_LOW_START_MV ... */
#define CHARGE_DUTY_START     20      /* ... else */
#define CHARGE_DUTY_FULL      20      /* full at or below this */
#define CHARGE_DUTY_CAP       95      /* the most with the peak at CHARGE_ON_MV or above */
#define CHARGE_PULSE_ON_TICKS 21      /* 100 ms in ticks of 4.615 ms on ... */
#define CHARGE_PULSE_BASE_MS  10000u  /* ... then off for (this / duty - 100) ms in whole ticks */
#define CHARGE_PULSE_ROW_MS   100     /* the row's pulse length, P+0x40 (fact 55) */
#define CHARGE_OS_TICK_US     4615    /* the stock's OS tick, 60/13 ms, as the stock rounds it */
/*
 * The steady path (D208, doc/powerd.md "The steady path"; the EL71 form): the end of every charge,
 * where the stock stays on its pulses of the PMIC's own current, whose peak reaches the in-pulse
 * limit long before the battery is full. A programmed current without pulses, by the stock's rule
 * for a USB supply (fact 37's stepped path with class 2's 400 and 100 mA): code 4, above
 * CHARGE_OFF_MV one step less, off from code 2.
 */
#define CHARGE_STEADY_MA       400
#define CHARGE_STEADY_STEP_MA  100
#define CHARGE_STEADY_LOW_MA   200  /* code 2, 150 mA: the last step, and the probe's first */
#define CHARGE_STEADY_START_MV 3900 /* a start with the battery at or above this has no pulses */
/*
 * The probe, a check for each L, before every steady stretch: no current and code 2, twice; then,
 * once a plug-in, code 4. The phone's own load only lowers L, by up to 400 mA times the resistance,
 * so the highest of the readings count, and "not limited" needs every comparison of neighbours to
 * say so, over CHARGE_PROBE_MOST rounds.
 * - Code 2 lifts L by CHARGE_PROBE_BIG_MV (1.1 ohm at 150 mA, 0.26 ohm at the PMIC's own 650 mA) or
 *   more: not limited; above CHARGE_PEAK_MV at once.
 * - Code 4 would lift L over CHARGE_PEAK_MV by the resistance found: code 2 stays, and the probe
 *   comes again after CHARGE_HOLD_TICKS.
 * - Code 4 lifts L by less than a quarter of its whole lift (250/400 are due) over code 2's: not
 *   limited.
 * After "not limited" the charges to the next plug-in are those without the steady path. A check
 * whose L passes CHARGE_PEAK_MV with the probe's current on comes at once (charge_early()).
 */
#define CHARGE_PROBE_LOW_MA   150 /* what code 2 is */
#define CHARGE_PROBE_ROUNDS   2
#define CHARGE_PROBE_MOST     4
#define CHARGE_PROBE_BIG_MV   170
#define CHARGE_PROBE_MIN_MV   100 /* code 4's lift: less is a weak charger, nothing to limit */
#define CHARGE_PROBE_PART     4
#define CHARGE_HOLD_TICKS     120u
#define CHARGE_PULSE_LIFT_X10 17 /* a pulse's peak to the current's lasting lift (fact 81) */
/* An end that isn't worth starting again after: the battery below CHARGE_RESTART_MV within
   CHARGE_FUTILE_FULL_TICKS checks (30 min) after a charge shorter than CHARGE_FUTILE_TICKS (5 min).
   The next start waits until it has fallen by CHARGE_FUTILE_DROP_MV more. Not after "not limited".
 */
#define CHARGE_FUTILE_TICKS      60u
#define CHARGE_FUTILE_FULL_TICKS 360u
#define CHARGE_FUTILE_DROP_MV    80
/* FW89's own, on the SGOLD forms: with no new AMC cycle for this many checks while cycles are fast,
   the readings are lost and charging pauses until there is one. */
#define CHARGE_STALE_CHECKS   2
/* FW89's own: how old a temperature may be (D98). */
#define CHARGE_TEMP_MAX_AGE_MS (2u * CHARGE_TICK_MS)

/*
 * The SGOLD forms (doc/hw/sgold-s66-charging.md): the same measurement, window, start,
 * restart, deadline and guard, with its own regulator and pause. Its battery row's words.
 */
enum charge_form {
	CHARGE_FORM_EL71,
	CHARGE_FORM_S66, /* the S66's and C6V's regulator */
	CHARGE_FORM_S65  /* the S65's, SL65's and CX70's */
};
#define CHARGE_S66_ON_MV      3950 /* row +0x1C: stepped/on-off more current below this */
#define CHARGE_S66_PULSE_L_MV 4200 /* row +0x24: the pulsed duty falls with L above this ... */
#define CHARGE_S66_PULSE_H_MV 4280 /* row +0x28: ... or with H above this */
/* The in-pulse limit on both forms (D121). With H above CHARGE_PEAK_HOLD_MV (the stock's guard
   level) the duty doesn't rise; above CHARGE_PEAK_MV (the S66 stock's H rule; the EL71 row
   carries the same 4280 at +0x2C, unused there) it falls by 5; above CHARGE_PEAK_HARD_MV by
   H - 4280, at least 20. */
#define CHARGE_PEAK_HOLD_MV   4250
#define CHARGE_PEAK_MV        4280
#define CHARGE_PEAK_HARD_MV   4350
#define CHARGE_PEAK_STEP      5
#define CHARGE_PEAK_HARD_STEP 20
#define CHARGE_S66_FAST_MV    4000 /* row +0x24 - 200: below this the duty rises by the step */
#define CHARGE_S66_DUTY_STEP  5    /* row +0x4C */
#define CHARGE_S66_DUTY_HALF  50   /* row +0x48 / 2: the start's duty with H below +0x24 */
#define CHARGE_S66_ONOFF_DK   2980 /* on-off: the on threshold falls 1 mV per 0.1 K below this */

#define CHARGE_REST_NONE UINT32_MAX

/* --- The AMC cycle (D107; doc/hw/charging.md facts 54, 69-75) ------------------------------ */

#define AMC_LAP     89     /* conversions a lap of the schedule ring (fact 71) */
#define AMC_FAST_MS 700u   /* the cycle while charging (fact 69) ... */
#define AMC_SLOW_MS 30000u /* ... and while stopped or full */
#define AMC_LAP_MS  (AMC_LAP * CHARGE_OS_TICK_US / 1000u)
/* No H at or below this (fact 32). */
#define AMC_HIGH_MIN_MV 2800

/* A cycle's battery samples. */
struct amc_cycle {
	int low, high;     /* the lowest and highest sample, high with those in bursts; -1 none */
	int pulse_low;     /* the lowest sample taken in a pulse; -1 none */
	unsigned n;        /* samples outside transmit bursts; the values above and below are of these */
	unsigned bursts;   /* samples in a transmit burst: only for amc.peak (fact 78) */
	unsigned in_pulse; /* of them, taken with PM_CHARGE_UC high */
	uint32_t rest_min; /* of the others, the shortest time since a pulse ended, ms */
	uint32_t low_rest; /* the lowest sample's (0 in a pulse); CHARGE_REST_NONE: no pulse before */
};

/*
 * One conversion slot per tick of 4.615 ms, through the stock's ring (fact 71): battery in slots 0,
 * 4-6 and 17-56, each converted at the end of its tick. A fast cycle samples throughout (the
 * stock's ADC mode 2 converts every 5.188 ms, free of the pulses, fact 74; one per tick is FW89's
 * choice, its L up to a millisecond more rested); a slow one only its last lap. The cycle's values
 * replace the last cycle's only when it had a battery sample outside a burst (fact 73).
 */
struct amc {
	struct amc_cycle cur, last;
	int peak;        /* the highest sample of the cycles since the last amc_take_high(), -1 none */
	int high;        /* amc_take_high()'s last answer, -1 none yet */
	uint32_t start_ms, period_ms;
};

void amc_init(struct amc *a, uint32_t period_ms, uint32_t now_ms);
/* A new period; the running cycle ends at its start plus it. */
void amc_rate(struct amc *a, uint32_t period_ms);
bool amc_battery_slot(unsigned slot);
/* The ring's battery slots as a bit mask of AMC_LAP bits. */
void amc_mask(uint32_t mask[(AMC_LAP + 31) / 32]);
/* Whether the ticks at now_ms convert: always in a fast cycle, in the last lap of a slow one. */
bool amc_sampling(const struct amc *a, uint32_t now_ms);
/* burst: taken in a transmit burst, which pulls the voltage down. Out of low and pulse_low, as in the
   stock (facts 54, 78): counted there, the charger would see the battery emptier than it is. */
void amc_sample(struct amc *a, int mv, bool pulse, bool burst, uint32_t rest_ms);
/* At now_ms: -1 the cycle runs on; else it ended, 1 with a battery sample, 0 without. */
int amc_end(struct amc *a, uint32_t now_ms);
/* A check's H (facts 32, 56): the highest sample of all cycles that ended since the last call. With
   none, or only one of AMC_HIGH_MIN_MV or less, the last H stays. */
int amc_take_high(struct amc *a);

/*
 * The sampling's health Q (charging.md facts 42, 83): +1 per cycle with a battery sample, up to
 * CHARGE_Q_MAX; without one, -1 per AMC_MISSES fast cycles or per slow one. Below CHARGE_Q_MIN,
 * about 118 s after the last sample, charging pauses. It falls by the time, not by the sampler's
 * cycles, so that a sampler that stopped is seen too.
 */
#define AMC_MISSES 8u
struct amc_health {
	uint32_t cycles; /* those with a battery sample */
	uint32_t period_ms;
	uint32_t heard_ms; /* the last sample's cycle end, or the last missed one counted since */
	uint8_t q, pace;   /* pace: missed cycles until the one that lowers q */
};
void amc_health_init(struct amc_health *h, uint32_t period_ms, uint32_t now_ms);
/* Q at now_ms, with the missed cycles until then counted. */
unsigned amc_health(struct amc_health *h, uint32_t period_ms, uint32_t now_ms);
/* A cycle with a battery sample ended. */
void amc_health_cycle(struct amc_health *h, uint32_t now_ms);

/* One check's inputs. */
struct charge_in {
	bool temp_ok; /* the board temperature was read for this check */
	int dk;       /* the board temperature, 0.1 K */
	bool busy;    /* a call: the stock's layer-1 state 0x10 (fact 43) in every state of it (D98) */
	bool channel; /* a dedicated channel is open, for a call or not: the stock's state 0x10 itself */
	bool radio; /* layer 1 runs: L is the cycle's lowest in-pulse sample, when it has one (D121) */
	unsigned q; /* the battery sampling's health, 0-100 (fact 42; amc_health) */
	uint32_t cycles; /* amc_health.cycles: the same as at the last check, no new reading */
	struct amc_cycle cycle; /* the last cycle with a battery sample, its high from amc_take_high();
	                           low < 0: none yet */
};

/* What the coming check of the probe measures. */
enum charge_probe_stage {
	PROBE_NONE,
	PROBE_REST, /* no current */
	PROBE_LOW,  /* code 2 */
	PROBE_TOP,  /* code 4 */
	PROBE_BACK, /* code 2 again */
};

struct charge {
	uint8_t form;            /* enum charge_form, kept across charge_present() */
	uint16_t pulse_ms;       /* the SGOLD forms' pulse, the row's +0x3C: 100 ms on the S66, else 102 */
	bool hold;               /* SGOLD: after a pause, start again only below CHARGE_RESTART_MV */
	bool uncapped;           /* SGOLD pulsed: the duty may pass 95. S66: from L below CHARGE_S66_ON_MV
	                            until L above CHARGE_OFF_MV; S65: H below CHARGE_OFF_MV */
	uint8_t stale;           /* SGOLD: checks since the last new AMC cycle, up to CHARGE_STALE_CHECKS */
	uint32_t cycles;         /* the last check's charge_in.cycles */
	bool unread;             /* the charge came to its end without a new reading */
	uint8_t state;           /* enum powerd_charge_state */
	uint8_t reason;          /* enum powerd_charge_reason */
	uint8_t resume;          /* the state INHIBITED returns to */
	uint8_t path;            /* enum powerd_charge_path */
	bool present;            /* a supply is in */
	bool supported;          /* it is a wall charger (class 1), or USB power on an SGOLD that takes it */
	bool usb;                /* the supply is USB power (class 2) */
	bool hyst;               /* the last battery temperature check failed */
	unsigned int guard;      /* consecutive checks above CHARGE_GUARD_MV */
	uint32_t ticks;          /* checks since the start */
	uint32_t deadline;       /* ticks allowed; stretched while paused or busy (fact 31) */
	int last_high, last_low; /* the last check's, corrected */
	int last_dk;             /* the last check's board temperature, -1 none */
	unsigned int current;    /* the regulator's current I, mA (CHARGE_NO_LIMIT: code 5) */
	unsigned int ceiling;    /* the regulator's ceiling: set at the start, then only lowered */
	bool keep;               /* SGOLD on/off: PM_CHARGE_UC stays as it is (power_charge_hold) */
	int duty;                /* the pulsed path's duty, 0-100 */
	unsigned int request;    /* mA asked for now; on the pulsed path the pulses switch it */
	unsigned int full_ticks; /* checks since the charge ended */
	int restart;             /* full: charge again below this instead of CHARGE_RESTART_MV; 0 */
	bool pulses_done;        /* this charge's pulses came to their end by themselves */
	struct charge_probe {    /* the steady path's, kept to the next plug-in */
		uint8_t stage;       /* enum charge_probe_stage */
		uint8_t rounds;      /* readings at code 2, then at code 4 */
		bool plain;          /* a comparison at code 2 was as the program would have it */
		bool limited;        /* the PMIC keeps to the programmed current */
		bool unlimited;      /* it doesn't: no steady path before the next plug-in */
		bool held;           /* code 4 would lift L too far: code 2 stays */
		uint16_t held_ticks;
		int last;           /* the check before's L */
		int rest, low, top; /* the highest L at no current, code 2 and code 4; -1 none */
		int lift;           /* over the resting L at 400 mA, mV; 0 not known */
	} probe;
	struct charge_step {     /* the last check's regulator inputs and result, for diagnostics */
		unsigned int samples, in_pulse, bursts, q;
		uint32_t rest_min; /* CHARGE_REST_NONE: no pulse before any reading */
		uint32_t low_rest; /* the same for the reading that gave L */
		int target, e;     /* the pulsed path's; 0 on the others */
		int duty_before, duty_after;
		bool pulse_l; /* L was the lowest in-pulse sample (radio on) */
		uint8_t peak; /* the in-pulse limit: 0 none, 1 held the duty, 2 lowered it, 3 hard */
	} step;
};

/*
 * The level shown while charging (D121, doc/powerd.md "The level shown while charging"):
 * an estimate for the user only; the gauge, the alerts, the charging and the charge log keep the
 * stock's values. With a supply charging, from the plug-in value it rises toward target(): the
 * level on the curve of L less DISPLAY_LIFT_MV and, on the pulsed path below the cap, the duty's
 * taper (DISPLAY_TAPER_PCT at the cap to DISPLAY_MAX_PCT at "full"), at most
 * DISPLAY_RATE_M_PER_MIN x duty; it never falls while plugged and is 100 at "full". Without a
 * supply it never rises: the estimate is held while the voltage's level is at least as high,
 * and never below the gauge. Between the rounds after an end that wasn't full (struct charge_end)
 * the estimate stands still at the resting voltage's level.
 */
#define DISPLAY_LIFT_MV        200 /* L over the resting voltage while charging (E71 log) */
#define DISPLAY_LIFT_USB_MV    50  /* the same with USB's 400 mA: an SK65 rose 48 mV, and fell 34 to 64 mV */
/* The same on the steady path: what the probe measured, for the current that flows; else 200. */
int charge_lift_mv(const struct charge *c);
#define DISPLAY_TAPER_PCT      90
#define DISPLAY_MAX_PCT        99
#define DISPLAY_RATE_M_PER_MIN 2000 /* 0.001 % a minute at duty 100: 2 %/min, 1.2 C */
#define DISPLAY_DT_MAX_MS      10000u
struct display_in {
	bool supplied; /* a supply that charges (not inhibited, not a fault) */
	uint8_t state; /* enum powerd_charge_state */
	uint8_t path;  /* enum powerd_charge_path */
	int duty;      /* the pulsed path's */
	int gauge_pct; /* the gauge's level: the floor */
	int l_pct;     /* the level of L - DISPLAY_LIFT_MV on the curve; -1 none */
	int volt_pct;  /* without a supply: the level of the battery's voltage on the curve */
	bool ended;    /* charge_end_rounds() */
	int rest_pct;  /* then: the level of charge_end's rest_mv; -1 none yet */
};
struct charge_display {
	int32_t shown_m; /* 0.001 %; -1 before the first update */
	int32_t volt_m;  /* the voltage's level at the last update without a supply; -1 none */
	uint32_t last_ms;
	bool plugged, plugged_seen;
};
void shown_init(struct charge_display *d);
int shown_update(struct charge_display *d, const struct display_in *in, uint32_t now_ms);

/*
 * What an end of the charge is worth (D121, doc/powerd.md "Full, or only ended"). The
 * regulator and the in-pulse limit judge by the voltage in the pulses, so on a battery with a high
 * resistance they end the charge long before it is full; it then starts again below
 * CHARGE_RESTART_MV, a round a minute. The first reading at rest after the end tells: at or above
 * CHARGE_RESTED_FULL_MV it is full, below it the user is told "charging" through all the rounds, at
 * the resting voltage's level. Only for the display and the gauge; the charging doesn't use it.
 */
#define CHARGE_RESTED_FULL_MV 4100   /* 95 to 98 % shown on the boards' curves */
#define CHARGE_RESTED_MS      10000u /* since the last pulse: the cell's quick recovery is over */
#define CHARGE_ROUND_TICKS    60u    /* 5 min of charging without an end: no round, a real charge */
struct charge_end {
	bool early;      /* the charge has ended since the plug-in, and not at a full battery */
	bool full;       /* it has ended at a full one; kept through the top-ups */
	int rest_mv;     /* the last L at rest since the end; 0 none yet */
	unsigned active; /* checks in a row while charging */
};
/* After each charge_tick(), with its cycle; zeroed at a plug. true: the verdict is new. */
bool charge_end_tick(
        struct charge_end *e, const struct charge *c, const struct amc_cycle *cycle);
/* Ended early and not charging for longer than a round since. */
bool charge_end_rounds(const struct charge_end *e);
/* The state for the user (enum powerd_charge_state): "full" only for a full battery, steady through
   the rounds and the top-ups. */
uint8_t charge_end_state(const struct charge_end *e, const struct charge *c);
/* The gauge's part of the check: gauge_charge_tick() with the verdict. */
void gauge_charge_end(
        struct gauge *g, const struct charge_end *e, const struct charge *c, uint32_t dt_ms);

/*
 * The supply's settle time (doc/hw/charging.md fact 76): the stock's charger controller reports a
 * supply only after the PMIC's state has held for 86 OS ticks (acc_charger_set_state A061D24C,
 * timer message 0x1A78), and its going at once. A supply bit seen for less (the USB bit while a
 * plug comes out) is never reported.
 */
#define CHARGER_SETTLE_MS 397u
struct charger_settle {
	uint8_t stable;  /* enum power_charger: the state reported */
	uint8_t pending; /* the PMIC's state since `since` */
	uint32_t since;
};
void charger_settle_init(struct charger_settle *s, uint8_t now_state);
uint8_t charger_settle(struct charger_settle *s, uint8_t raw, uint32_t now_ms);
/* Until the pending state settles; UINT32_MAX with nothing pending. */
uint32_t charger_settle_wait_ms(const struct charger_settle *s, uint32_t now_ms);
/* charger_settle() after the PMIC events since the last call: removed when one of them said
   "none", which is reported though the charger may be back by now (charging.md fact 77). */
uint8_t charger_settle_events(struct charger_settle *s, bool removed, uint8_t raw, uint32_t now_ms);

void charge_init(struct charge *c);
const char *charge_peak_name(uint8_t peak);
/* charge_init() in the given form (enum charge_form) and, for the S66's, its pulse length. */
void charge_init_form(struct charge *c, uint8_t form, unsigned pulse_ms);
/*
 * The supply came, changed or went (enum power_charger); going clears everything, faults
 * included. A USB supply but on the SGOLD forms, or any supply when !allowed (power_charge_supported(),
 * power_charge_usb()), is refused:
 * INHIBITED, reason UNSUPPORTED. True on a change.
 */
bool charge_present(struct charge *c, int charger, bool allowed);
/* Stops charging until the supply is taken out (FAULT, reason). True on a change. */
bool charge_fault(struct charge *c, uint8_t reason);
/* Whether the check is due before its time: the probe's current is on and the last cycle's L has
   passed CHARGE_PEAK_MV. The lowest sample, so the cycle has none from before the current. */
bool charge_early(const struct charge *c, const struct amc_cycle *cycle, bool radio);
/* The check every CHARGE_TICK_MS while a supply is in, on in->cycle's L and H. The PMIC's
   events don't reach it (D107). True on a change of state, reason, path or regulator current. */
bool charge_tick(struct charge *c, const struct charge_in *in, uint32_t now_ms);
/*
 * What of the checks goes into the system log (doc/powerd.md, "Reports"). A battery kept full
 * goes full, wait, active and back about once a minute: each normal state, and each kind of peak,
 * is logged once a period, everything else (a fault, a pause, another answer from platform/power)
 * at every change, and a line that sums the period up at its end.
 */
#define CHARGE_REPORT_MS 600000u
struct charge_report {
	bool on;
	uint32_t since;
	unsigned seen, seen_peaks; /* a bit per state and per peak kind logged this period */
	uint8_t state, reason;     /* the last logged or passed over */
	uint8_t path;              /* the last seen ... */
	unsigned current;          /* ... and its current */
	int ret;
	unsigned checks, changes, peaks; /* this period's */
	int high, low;                   /* its highest H and lowest L, -1 none */
};
enum {
	CHARGE_REPORT_STATE = 1u << 0,  /* the state's line */
	CHARGE_REPORT_DETAIL = 1u << 1, /* with the timer's and the step's: something is wrong */
	CHARGE_REPORT_PEAK = 1u << 2,
	CHARGE_REPORT_SUM = 1u << 3, /* the period's line, then charge_report_next() */
	CHARGE_REPORT_STEP = 1u << 4, /* with the state's: the steady path's current changed */
};
/* After every check (CHECK) and every change: what to log, as a bit mask. RET is
   power_charge_request()'s last answer. */
unsigned charge_report(struct charge_report *r, const struct charge *c, int ret, bool check,
        uint32_t now);
void charge_report_next(struct charge_report *r, uint32_t now);
/* Whether the check just done is worth a line in the charging log's file: the duty or the state
   moved, the peak limit acted, or a minute has passed. *last is the last line's time. */
bool charge_check_due(const struct charge *c, uint8_t *state, uint32_t *last, uint32_t now);
/* The current to ask for; on the pulsed path the pulses (charge_pulse_ticks) switch it. */
unsigned int charge_output(struct charge *c);
/* The pulsed path's timing in ticks (fact 55): on 0 no pulses; off 0 the current stays on. */
void charge_pulse_ticks(const struct charge *c, unsigned *on, unsigned *off);
/* The off period at a duty in whole ticks; 0 from duty 96 (fact 55). */
unsigned charge_off_ticks(int duty);
/* The S66's: on for pulse_ms in ticks; off for the period (pulse_ms * 100 / duty ms in ticks) less
   the on ticks, 0 when the period isn't longer (A0AA68D4, A0AA6CC8). */
unsigned charge_s66_on_ticks(unsigned pulse_ms);
unsigned charge_s66_off_ticks(unsigned pulse_ms, int duty);
/* The same in ms, for the logs. */
uint32_t charge_off_ms(int duty);
/* The AMC's period for the state: fast while waiting or charging, else slow (fact 69). */
uint32_t charge_amc_period(const struct charge *c);
/* The last check ran the pulsed path with L close to its target (-60 <= e < 10; battery.md fact 43).
   Unlike the stock's, not with an L from inside a pulse: that is there at 60 to 70 % (D121). */
bool charge_near_target(const struct charge *c);
/* The stock's battery-process status for the gauge (fact 41): 1 waiting, 2 charging, 3 full,
   4 fault, 5 paused; 0 without a supply. */
unsigned charge_status(const struct charge *c);
/* Whether a supply in this state (enum powerd_charge_state) powers the phone: waiting, charging or
   full. Not after a fault, paused, or waiting for a warm battery to cool: it gives no current then
   (owner decision S3, D120). */
bool charge_supplies(uint8_t state, uint8_t reason);
const char *charge_state_name(unsigned int state);
const char *charge_reason_name(unsigned int reason);
const char *charge_path_name(unsigned int path);
