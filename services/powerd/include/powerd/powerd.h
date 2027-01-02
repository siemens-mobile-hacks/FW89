/* SPDX-License-Identifier: MIT */
/*
 * powerd: the power policy (doc/architecture.md section 6, "Power"; doc/powerd.md). One thread
 * owns the battery gauge, the low-battery warning and shutdown, the backlight (brightness,
 * timeout, dimming), the automatic keypad lock, the idle DSP clock gating, the clean switch-off
 * and the charge-only start mode, and supervises charging: from the battery voltage, the
 * temperature, the time, calls and the PMIC's faults it runs the stock's charging state machine
 * and asks platform/power for the current (D98; refused on phones not decoded yet).
 *
 * Bus: endpoint BUS_EP_POWERD. Events on BUS_TOPIC_BATTERY:
 *   POWERD_EVT_CHARGER  struct power_charger_event (platform/power.h), as the PMIC reports it
 *   POWERD_EVT_BATTERY  struct powerd_battery, on every change and every 60 s
 *   POWERD_EVT_SCREEN   struct powerd_screen, when the backlight state changes
 *   POWERD_EVT_AUTOLOCK no payload: the keypad lock's time without keys has passed
 *   POWERD_EVT_ALERT    struct powerd_alert: show the low-battery or battery-empty dialog
 *   POWERD_EVT_MODE     struct powerd_mode: another mode, enum powerd_mode_id
 *   POWERD_EVT_SHUTDOWN struct powerd_shutdown: switching off now
 *   POWERD_EVT_UNSAVED  struct powerd_req: the setting .id couldn't be saved (.value the negative
 *                       errno) and has its saved value again
 * Requests (payload struct powerd_req unless noted; replies carry status 0 or a negative errno):
 *   POWERD_REQ_VIBRATE .id strength 0..100, .value milliseconds (-1 until cancelled).
 *                      Zero in either field cancels this sender's pulse. With
 *                      POWERD_VIBRATE_JAVA in .id it follows the stock's rules for a MIDlet
 *                      (doc/hw/vibra.md, "The same MIDlet on both"). The reply's .value is the
 *                      motor's drive, 0..84. A plain pulse is cut into the stock's plainest
 *                      rhythm (doc/hw/vibra.md, "The limit"). With POWERD_VIBRATE_PATTERN .id is
 *                      an enum powerd_pattern, repeated for .value ms; asked again by the same
 *                      sender while it plays, it goes on without a break. Other requests get
 *                      -EBUSY until it is over.
 *   POWERD_REQ_PATTERNS  reply .id the pattern this phone's stock rings with, .value the ones it
 *                        offers, bit N for number N
 *   POWERD_REQ_STATUS    reply struct powerd_status
 *   POWERD_REQ_POWEROFF  the clean switch-off (one-way is fine; it doesn't return)
 *   POWERD_REQ_ACTIVITY  a key was pressed: restarts the timers, lights the screen (the
 *                        UI's first one, after its first frame, lights it at start)
 *   POWERD_REQ_GET, _SET a setting (enum powerd_setting) in .id/.value; reply struct powerd_req
 *   POWERD_REQ_INHIBIT   .value 1: no backlight or lock timeouts (the UI's test hold and its
 *                        pause), 0: back to normal
 *   POWERD_REQ_SWITCH_ON leave charge-only or alarm mode for the normal start
 *   POWERD_REQ_ALARM     .value 1: an alarm rings in charge-only mode, which becomes alarm mode;
 *                        0: alarm mode is over: charge-only with a charger in, else a switch-off
 *   POWERD_REQ_FAKE      debug builds: .id POWERD_FAKE_MV (mV, 0 off), POWERD_FAKE_CHARGER
 *                        (enum power_charger, 0 off), POWERD_FAKE_TEMP (0.1 K, -1 failed, 0 off)
 *                        or POWERD_FAKE_EVENTS (charger event bits, once)
 *   POWERD_REQ_SCREEN_OFF the backlight off now, as its timeout does (END held on the idle
 *                        screen); the next key lights it, the keypad lock's timer goes on.
 *                        .value > 0: that many ms from now, unless activity comes first
 *   POWERD_REQ_MAIN      .value 1: the idle screen is in front with nothing over it (SGOLD reduces
 *                        the panel 30 s after the light then), 0: it isn't
 *   POWERD_REQ_SLIDER    .value 1: the slider is closed, the keypad's light stays off; 0: it isn't,
 *                        and as POWERD_REQ_ACTIVITY (the EL71 and the SL65)
 *   POWERD_REQ_RESTART   the clean switch-off's steps, then a reset (one-way; doesn't return)
 *   POWERD_REQ_UPDATE    writes the update powerd_update_set() has: reply 0, -EAGAIN if the battery
 *                        is too low, or -EINVAL; after 0 the restart's steps, then the updater
 *   POWERD_REQ_CHARGE_DIAG    reply struct powerd_charge_diag (the charging diagnostics view)
 *   POWERD_REQ_CHARGE_HISTORY reply struct powerd_charge_history: the last state changes
 *
 * Console lines (test/emu/powerd_test.py):
 *   powerd: start mode=<normal|charge|alarm> reason=<key|charger|alarm|none> mv=<mV>
 *   powerd: battery mv=<estimate> raw=<reading> offset=<mV> load=<0|1> capacity=<0-100>
 *           percent=<0-100> charger=<..> alert=<none|low|empty> [fake]
 *   powerd: switch on               (charge-only or alarm mode left)
 *   powerd: alarm <rings|over>      (POWERD_REQ_ALARM)
 *   powerd: screen <on|dim|off> level=<0-5>
 *   powerd: slider <open|closed>
 *   powerd: panel <reduced|full> <0|-errno>   (POWERD_REQ_MAIN; SGOLD, panels that have the mode)
 *   powerd: backlight level=<0-5> error <-errno>[, again]   (a write failed; "again": tried
 *                                   again in 100 ms, up to 5 times)
 *   powerd: autolock
 *   powerd: alert <low|empty> percent=<n>
 *   powerd: charge state=<none|wait|active|full|fault|inhibited> reason=<..>
 *           path=<none|stepped|pulsed|on-off|steady> code=<0-5> current=<mA> duty=<0-100> high=<mV>
 *           low=<mV> temp=<board 0.1 K|-> battery=<0.1 K|->   (on a change; on the
 *           steady path at each step of the current too)
 *   powerd: charge steady current <limited|NOT limited> rest=<mV> code2=<mV> code4=<mV>
 *   powerd: charge steady current stays at 150 rest=<mV> code2=<mV>
 *   powerd: charge ended <early|full> rest=<mV>
 *   powerd: charge starts again below <mV>
 *   powerd: charge timer ticks=<n> deadline=<n> q=<0-100> busy=<0|1> request=<mA> ret=<0|-errno>
 *   powerd: charge step q=<n> ...   (both after the state's line when something is wrong)
 *                                   SGOLD phones have one line of their own (sgold_charge.c)
 *   powerd: dsp <gated|busy|error> <ret>
 *   powerd: shutdown <reason>      powerd: restart <reason>      powerd: sync
 */
#ifndef FW89_POWERD_POWERD_H
#define FW89_POWERD_POWERD_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "bus/bus.h"
#include "platform/logs.h"

enum powerd_mode_id {
	POWERD_MODE_NORMAL = 0,
	POWERD_MODE_CHARGE = 1, /* started by the charger alone: charging screen only */
	POWERD_MODE_ALARM = 2,  /* started by the RTC's alarm: the sound and the dialog only */
};

enum powerd_alert_id {
	POWERD_ALERT_NONE = 0,
	POWERD_ALERT_LOW = 1,   /* 10 % or less: "Battery low", once more after 5 min */
	POWERD_ALERT_EMPTY = 2, /* at the cut-off voltage: the switch-off countdown, cancelled when it
	                           clears (a charger, the voltage back above the cut-off) */
};

enum powerd_screen_state {
	POWERD_SCREEN_ON = 0,
	POWERD_SCREEN_DIM = 1,
	POWERD_SCREEN_OFF = 2,
};

enum powerd_setting {
	POWERD_SET_BRIGHTNESS = 1,  /* 1 .. 5 */
	POWERD_SET_BACKLIGHT_S = 2, /* seconds the backlight stays on */
	POWERD_SET_AUTOLOCK_S = 3,  /* seconds without keys before the keypad locks, 0 never */
	POWERD_SET_ERASE_SUSPEND = 4, /* 1: reads and short writes can suspend a disk erase */
};

/* POWERD_REQ_SET's value for the setting's default (Settings' reset). */
#define POWERD_VALUE_DEFAULT INT32_MIN
#define POWERD_VIBRATE_JAVA    0x100
#define POWERD_VIBRATE_PATTERN 0x200
#define POWERD_VIBRATE_NOTE    0x400 /* an alert's: not with a charger or a cable in */
#define POWERD_VIBRATE_ONCE    (-2) /* .value with a pattern: play it once */

/* The stock's vibration patterns. An image has those its build found in the fullflash. */
enum powerd_pattern {
	POWERD_PATTERN_STANDARD = 2, /* EL71, E71, S75, S68: the stock's own numbers */
	POWERD_PATTERN_CHOPPER = 3,
	POWERD_PATTERN_UFO = 4,
	POWERD_PATTERN_SHOCK = 5,
	POWERD_PATTERN_MOSQUITO = 6,
	POWERD_PATTERN_TRAIN = 7,
	POWERD_PATTERN_PULSE = 8, /* SGOLD: the tunes its stocks ring with (doc/hw/vibra.md) */
	POWERD_PATTERN_SWELL = 9,
	POWERD_PATTERN_QUICK = 10,
	POWERD_PATTERN_END,
	POWERD_PATTERN_TEST = 31, /* the stock's own test: 1 s on, 1 s off; SGOLD: as it rings */
};

enum powerd_fake {
	POWERD_FAKE_MV = 1,
	POWERD_FAKE_CHARGER = 2,
	POWERD_FAKE_TEMP = 3,   /* the board temperature in 0.1 K, -1 a failed reading, 0 off */
	POWERD_FAKE_EVENTS = 4, /* POWER_CHARGER_EVT_* bits, handled once as if the PMIC sent them */
};

/*
 * The charging supervision's state (doc/powerd.md, "Charging supervision"), numbered as the
 * stock's status values (doc/hw/charging.md fact 41).
 */
enum powerd_charge_state {
	POWERD_CHARGE_NONE = 0,      /* no charger */
	POWERD_CHARGE_WAIT = 1,      /* a charger, the start conditions not met yet */
	POWERD_CHARGE_ACTIVE = 2,    /* charging: the regulator runs */
	POWERD_CHARGE_FULL = 3,      /* full: watching for the restart voltage */
	POWERD_CHARGE_FAULT = 4,     /* stopped until the charger is taken out */
	POWERD_CHARGE_INHIBITED = 5, /* stopped until the reason clears */
};

/* Why the supervision is in FAULT or INHIBITED. */
enum powerd_charge_reason {
	POWERD_CHARGE_OK = 0,
	POWERD_CHARGE_PMIC_OVERVOLTAGE = 1, /* IRQ_STATUS_2 bit 5; only logged (D107) */
	POWERD_CHARGE_OVERVOLTAGE = 2,      /* the battery above 4250 mV for 11 checks (fault) */
	POWERD_CHARGE_SHORT = 3,            /* IRQ_STATUS_2 bit 1; only logged */
	POWERD_CHARGE_UNEXPECTED = 4,       /* IRQ_STATUS_2 bit 2; only logged */
	POWERD_CHARGE_TIMEOUT = 5,          /* 3 hours of charging without full (fault) */
	POWERD_CHARGE_TEMPERATURE = 6,      /* outside the battery's window, or the board too hot */
	POWERD_CHARGE_NO_TEMPERATURE = 7,   /* no fresh temperature reading */
	POWERD_CHARGE_NO_VOLTAGE = 8,       /* no battery reading since the last check */
	POWERD_CHARGE_UNSUPPORTED = 9,      /* a USB supply, or a phone whose stock isn't decoded */
	POWERD_CHARGE_REFUSED = 10,         /* platform/power refused or failed the request (fault) */
};
/* The stock's regulator path (doc/hw/charging.md facts 37, 44). */
enum powerd_charge_path {
	POWERD_PATH_NONE = 0,
	POWERD_PATH_STEPPED = 1, /* the board outside 20-40 C: 450 mA steps, code 4 */
	POWERD_PATH_PULSED = 2,  /* idle: code 5 for 97 ms of every 10000/duty ms */
	POWERD_PATH_ONOFF = 3,   /* in a call: code 5 on below 4100 mV, off above 4200 */
	POWERD_PATH_STEADY = 4,  /* FW89's own (D208), the charge's end: codes 4, 3, 2 without pulses */
};

struct powerd_battery {
	uint16_t mv;       /* the estimated unloaded voltage, smoothed over minutes */
	uint16_t raw_mv;   /* the last reading */
	int16_t offset_mv; /* added to the reading for its load (services/powerd/src/core.h) */
	uint8_t percent;   /* the level shown */
	uint8_t capacity;
	uint8_t charger;       /* enum power_charger */
	uint8_t charging;      /* supply present without a latched fault, see charge for current state */
	uint8_t alert;         /* enum powerd_alert_id: the level's state, not a request to show it */
	uint8_t fake;          /* faked values (debug) */
	uint8_t loaded;        /* the reading was taken under load: the screen lit, playback */
	uint8_t charge;        /* enum powerd_charge_state */
	uint8_t charge_reason; /* enum powerd_charge_reason */
};

/* The charging diagnostics (doc/powerd.md, "Charging diagnostics"). */
struct powerd_charge_diag {
	uint8_t state;       /* enum powerd_charge_state */
	uint8_t reason;      /* enum powerd_charge_reason */
	uint8_t path;        /* enum powerd_charge_path */
	uint8_t code;        /* the current code last asked for, 0-5 (charging.md fact 15) */
	uint8_t duty;        /* the pulsed path's duty, 0-100 */
	uint8_t q;           /* the battery sampling's health, 0-100 */
	uint8_t busy;        /* a call: the stock's layer-1 state 0x10 */
	uint8_t fault;       /* the last FAULT's reason since start, 0 none */
	int16_t high, low;   /* the last check's corrected readings, mV; -1 none */
	int16_t board_dk;    /* the board temperature, 0.1 K; -1 none */
	int16_t battery_dk;  /* the battery's estimate (board - 3 K), 0.1 K; -1 none */
	uint16_t ticks;      /* checks since the start of charging */
	uint16_t deadline;   /* the limit for ticks */
	uint16_t current;    /* the regulator's current, mA (0xFFFF: code 5) */
	int16_t ret;         /* platform/power's last answer */
	uint32_t fault_s;    /* when the last fault came, seconds since start */
	uint32_t now_s;      /* seconds since start */
	/* The last check's regulator step: */
	int16_t target;      /* the pulsed path's target, mV; 0 on the others */
	int16_t e;           /* low - target, mV */
	uint8_t step_q;      /* q as the check used it */
	uint8_t duty_before; /* the duty before the step; duty above is after it */
	uint8_t samples;     /* readings in the check's interval */
	uint8_t in_pulse;    /* of them, taken during a pulse */
	uint16_t rest_min;   /* the shortest time from a pulse's end to a reading, ms; 0xFFFF none */
	uint16_t low_rest;   /* the same for the lowest reading (L) */
};
#define POWERD_CHARGE_HISTORY 6
struct powerd_charge_change {
	uint32_t s;     /* seconds since start */
	uint8_t state;  /* enum powerd_charge_state */
	uint8_t reason; /* enum powerd_charge_reason */
	uint8_t path;   /* enum powerd_charge_path */
	uint8_t code;
};
struct powerd_charge_history {
	uint8_t count; /* entries, the newest first */
	uint8_t reserved[3];
	struct powerd_charge_change at[POWERD_CHARGE_HISTORY];
};
static_assert(sizeof(struct powerd_charge_diag) <= BUS_PAYLOAD_MAX, "charge diag payload");
static_assert(sizeof(struct powerd_charge_history) <= BUS_PAYLOAD_MAX, "charge history payload");
struct powerd_screen {
	uint8_t state; /* enum powerd_screen_state */
	uint8_t level; /* backlight level 0 .. 5 */
};

struct powerd_alert {
	uint8_t alert;   /* enum powerd_alert_id */
	uint8_t percent; /* the level */
	uint8_t seconds; /* EMPTY: the countdown before the switch-off */
};

struct powerd_mode {
	uint8_t mode; /* enum powerd_mode_id */
};

struct powerd_shutdown {
	char reason[24];
	uint8_t restart; /* a restart (powerd_restart), not a switch-off */
};

struct powerd_req {
	int32_t id;
	int32_t value;
};

struct powerd_status {
	struct powerd_battery battery;
	struct powerd_screen screen;
	uint8_t mode;  /* enum powerd_mode_id */
	uint8_t start; /* enum power_start */
	uint8_t inhibit;
	uint8_t reserved;
	uint16_t brightness;
	uint16_t backlight_s;
	uint16_t autolock_s;
};

static_assert(sizeof(struct powerd_status) <= BUS_PAYLOAD_MAX, "powerd status payload");
static_assert(sizeof(struct powerd_shutdown) <= BUS_PAYLOAD_MAX, "powerd shutdown payload");

/* The countdown of the battery-empty dialog (doc/ui/README.md, "battery-empty"). */
#define POWERD_EMPTY_COUNTDOWN_S 10

/* The charging log (doc/powerd.md, "Charging log"): a line a minute while a charger is in; at
   64 KiB the file becomes the .old one. In the logs directory (D101, D113). */
#define POWERD_CHARGE_LOG     PLATFORM_LOG_DIR "/powerd-charge.log"
#define POWERD_CHARGE_LOG_OLD PLATFORM_LOG_DIR "/powerd-charge.old.log"

/*
 * Opens the endpoint, reads the settings, takes the first battery readings and decides the start
 * mode (normal, charge-only or alarm; a battery too low to start switches off here), then starts
 * the thread. Call before the UI. Returns the mode, or a negative errno (then the mode is normal
 * and the backlight is left to the caller).
 */
int powerd_start(void);
#ifdef FW89_SGOLD_FULL
/* The same for the storage's setup screen: normal mode whatever started the phone. */
int powerd_start_setup(void);
#endif
/* Block while the phone is in charge-only mode, and until it is in the normal one (fw89_main: the
   sound's start and the rest of the start wait). */
void powerd_wait_sound(void);
void powerd_wait_normal(void);
/* The clean switch-off from any thread: audio stop, sync, platform power_off(). */
void powerd_shutdown(const char *reason) __attribute__((noreturn));
/* The same steps, then platform power_restart(): a RAM boot returns to the flash boot path. */
void powerd_restart(const char *reason) __attribute__((noreturn));

/* A firmware update ready to be written (platform/updater.h updater_run's arguments), for
 * POWERD_REQ_UPDATE. What it points to stays as it is until the request fails. */
struct updater_request;
struct powerd_update {
	const void *program;
	size_t program_size;
	struct updater_request *request;
	size_t capacity;
	int fd;
};
void powerd_update_set(const struct powerd_update *u);
/* The least battery level an update starts at, with a charger too: nothing charges during it. An
 * SGOLD phone whose battery FW89 can't read (powerd_reads_battery) starts one at any level. */
#define POWERD_UPDATE_PERCENT 30
#ifdef FW89_SGOLD_FULL
bool powerd_reads_battery(void);
#endif

#endif
