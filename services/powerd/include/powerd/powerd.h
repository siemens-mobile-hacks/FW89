/* SPDX-License-Identifier: MIT */
/*
 * powerd: the power policy (doc/architecture.md section 6, "Power"; doc/powerd.md). One thread
 * owns the battery gauge, the low-battery warning and shutdown, the backlight (brightness,
 * timeout, dimming), the automatic keypad lock, the idle DSP clock gating, the clean switch-off
 * and the charge-only start mode. It reads the charger state from platform/power and never
 * controls charging (D34).
 *
 * Bus: endpoint BUS_EP_POWERD. Events on BUS_TOPIC_BATTERY:
 *   POWERD_EVT_CHARGER  struct power_charger_event (platform/power.h), as the PMIC reports it
 *   POWERD_EVT_BATTERY  struct powerd_battery, on every change and every 60 s
 *   POWERD_EVT_SCREEN   struct powerd_screen, when the backlight state changes
 *   POWERD_EVT_AUTOLOCK no payload: the keypad lock's time without keys has passed
 *   POWERD_EVT_ALERT    struct powerd_alert: show the low-battery or battery-empty dialog
 *   POWERD_EVT_MODE     struct powerd_mode: charge-only mode left (END held) or entered
 *   POWERD_EVT_SHUTDOWN struct powerd_shutdown: switching off now
 * Requests (payload struct powerd_req unless noted; replies carry status 0 or a negative errno):
 *   POWERD_REQ_STATUS    reply struct powerd_status
 *   POWERD_REQ_POWEROFF  the clean switch-off (one-way is fine; it doesn't return)
 *   POWERD_REQ_ACTIVITY  a key was pressed: restarts the timers, lights the screen (the
 *                        UI's first one, after its first frame, lights it at start)
 *   POWERD_REQ_GET, _SET a setting (enum powerd_setting) in .id/.value; reply struct powerd_req
 *   POWERD_REQ_INHIBIT   .value 1: no backlight or lock timeouts (the UI's test hold and its
 *                        pause), 0: back to normal
 *   POWERD_REQ_SWITCH_ON leave charge-only mode for the normal start
 *   POWERD_REQ_FAKE      debug builds: .id POWERD_FAKE_MV (mV, 0 off) or POWERD_FAKE_CHARGER
 *                        (enum power_charger, 0 off)
 *   POWERD_REQ_SCREEN_OFF the backlight off now, as its timeout does (END held on the idle
 *                        screen); the next key lights it, the keypad lock's timer goes on
 *   POWERD_REQ_RESTART   the clean switch-off's steps, then a reset (one-way; doesn't return)
 *
 * Console lines (test/emu/powerd_test.py):
 *   powerd: start mode=<normal|charge> reason=<key|charger|alarm|none> mv=<mV>
 *   powerd: battery mv=<estimate> raw=<reading> offset=<mV> load=<0|1> capacity=<0-100>
 *           percent=<0-100> charger=<..> alert=<none|low|empty> [fake]
 *   powerd: switch on               (charge-only mode left)
 *   powerd: screen <on|dim|off> level=<0-5>
 *   powerd: backlight level=<0-5> error <-errno>[, again]   (a write failed; "again": tried
 *                                   again in 100 ms, up to 5 times)
 *   powerd: autolock
 *   powerd: alert <low|empty> percent=<n>
 *   powerd: dsp <gated|busy|error> <ret>
 *   powerd: shutdown <reason>      powerd: restart <reason>      powerd: sync
 */
#ifndef FW89_POWERD_POWERD_H
#define FW89_POWERD_POWERD_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "bus/bus.h"

enum powerd_mode_id {
	POWERD_MODE_NORMAL = 0,
	POWERD_MODE_CHARGE = 1, /* started by the charger alone: charging screen only */
};

enum powerd_alert_id {
	POWERD_ALERT_NONE = 0,
	POWERD_ALERT_LOW = 1,   /* 10 % or less: "Battery low" once */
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
};

/* POWERD_REQ_SET's value for the setting's default (Settings' reset). */
#define POWERD_VALUE_DEFAULT INT32_MIN

enum powerd_fake {
	POWERD_FAKE_MV = 1,
	POWERD_FAKE_CHARGER = 2,
};

struct powerd_battery {
	uint16_t mv;       /* the estimated unloaded voltage, smoothed over minutes */
	uint16_t raw_mv;   /* the last reading */
	int16_t offset_mv; /* added to the reading for its load (services/powerd/src/core.h) */
	uint8_t percent;   /* the level shown */
	uint8_t capacity;
	uint8_t charger;  /* enum power_charger */
	uint8_t charging; /* a charger or USB supply is in */
	uint8_t alert;    /* enum powerd_alert_id: the level's state, not a request to show it */
	uint8_t fake;     /* faked values (debug) */
	uint8_t loaded;   /* the reading was taken under load: the screen lit, playback */
};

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
   64 KiB the file becomes the .old one. */
#define POWERD_CHARGE_LOG     "/data/powerd-charge.log"
#define POWERD_CHARGE_LOG_OLD "/data/powerd-charge.old.log"

/*
 * Opens the endpoint, reads the settings, takes the first battery readings and decides the start
 * mode (normal or charge-only; a battery too low to start switches off here), then starts the
 * thread. Call before the UI. Returns the mode, or a negative errno (then the mode is normal and
 * the backlight is left to the caller).
 */
int powerd_start(void);
/* Blocks while the phone is in charge-only mode (fw89_main: the rest of the start waits). */
void powerd_wait_normal(void);
/* The clean switch-off from any thread: audio stop, sync, platform power_off(). */
void powerd_shutdown(const char *reason) __attribute__((noreturn));
/* The same steps, then platform power_restart(): a RAM boot returns to the flash boot path. */
void powerd_restart(const char *reason) __attribute__((noreturn));

#endif
