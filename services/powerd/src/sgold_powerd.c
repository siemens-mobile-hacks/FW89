/* SPDX-License-Identifier: MIT */
/*
 * SGOLD powerd: the battery monitor (sgold_battery.c), charging on the boards that
 * charge (sgold_charge.c), the low-battery alerts and the switch-off of an empty battery
 * (sgold_low.c) and the backlight's timeout (core.h's policy). The UI's first activity, after its
 * first frame, lights the screen; keys keep it lit; the timeout dims and fades it, then turns it
 * off, at the brightness setting's PWM (doc/hw/backlight.md facts 9, 10).
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <audiod/audiod.h>
#ifdef FW89_BLUETOOTH
#include <bluetooth/service.h>
#endif
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/accessory.h>
#include <platform/display.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/power.h>
#include <platform/sgold_storage.h>
#include <platform/updater.h>
#include <platform/watchdog.h>
#include <powerd/off_limit.h>
#include <powerd/powerd.h>
#include <safefile/unfinished.h>
#include <storaged/storaged.h>
#include <telephony/telephony.h>

#include "core.h"
#include "fakes.h"
#include "light.h"
#include "vibration.h"
#include "io.h"
#include "panel_rest.h"
#include "power_settings.h"
#include "power_use.h"
#include "sgold_charge.h"
#include "sgold_gauge.h"
#include "sgold_low.h"
#include "sleep_hangs.h"

#define SAMPLE_MS  2000u
#define WDT_TIMEOUT_MS 10000u /* as powerd.c: the loop wakes at least every SAMPLE_MS */
#define PUBLISH_MS 60000u
#define LOOP_MS    500u /* the charger's events */
#define IO_FLUSH_MS 6000u /* as powerd.c */
#define SHUTDOWN_UI_MS 1000u /* as powerd.c */
#define MUSIC_SAVE_MS 8000 /* as powerd.c */
#define START_CONFIRM_MS 400u /* as powerd.c */
#define STOP_TIMEOUT 2500 /* audiod's stop, a recording's last write in it */
#define FILES_MS 180000u /* as powerd.c */

static struct powerd_status status = {
        .screen.state = POWERD_SCREEN_OFF, .mode = POWERD_MODE_NORMAL};
static struct bus *bus;
static struct policy pol;
static bool battery;
static bool playing;
static struct sgold_low low_state;
static struct sgold_discharge discharge;
static int wdt = -1;
static struct fakes fakes;
static bool resample; /* a faked value: a reading now */
static struct panel_rest rest;
static bool main_screen; /* POWERD_REQ_MAIN */
/* status.mode, for the threads in powerd_wait_*() */
static pthread_mutex_t mode_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mode_cv = PTHREAD_COND_INITIALIZER;

static int read_battery(struct power_battery *bat) {
	if (!fakes.mv)
		return power_battery_read(bat);
	*bat = (struct power_battery){.mv = fakes.mv};
	return 0;
}

#ifdef CPU_SCCU_SLEEP
static void say(const char *line) {
	printf("powerd: %s\n", line);
	fflush(stdout);
}

/* Before the first sleep. */
static void sleep_history(void) {
	const uint32_t build = platform_build_id();
	const int32_t kept = sleep_hangs_next(powerd_state_get(POWERD_STATE_SLEEP), build, cpu_sleep_hung());
	const unsigned int n = sleep_hangs_count(kept, build);

	powerd_state_save(POWERD_STATE_SLEEP, kept);
	if (n < SLEEP_HANGS_MAX)
		return;
	cpu_sleep_forbid();
	printf("powerd: no deep sleep with this build: it hung in %u runs\n", n);
}

/* The first temperature lets the phone sleep without a network (platform/cpu.h). */
static void sleep_follows(uint32_t now) {
	struct power_temperature t;

	cpu_sleep_temperature(power_temperature_read(&t) == 0 ? t.dk : 0);
	power_use(&(struct power_use_now){.dark = pol.screen == POWERD_SCREEN_OFF,
	                  .supplied = status.battery.charger != POWER_CHARGER_NONE,
	                  .percent = status.battery.percent},
	        now, say);
}
#else
static void sleep_history(void) {
}

static void sleep_follows(uint32_t now) {
	(void)now;
}
#endif

static struct charge_display disp;
static int plug_pct = -1; /* the level when the supply came, held while it charges */

/* With a supply in, the voltage is the AMC cycle's L, as the stock's gauge's (charging.md fact
   40); while it charges the level is the plug-in one, as the stock's (battery.md facts 42, 43),
   and the level shown rises from it (D121). */
static int sample(struct powerd_battery *out, uint32_t now, bool startup) {
	struct power_battery bat;
	int ret = read_battery(&bat);
	if (ret < 0)
		return ret;
	int mv = bat.mv;
	bool low = !fakes.mv && sgold_charge_low(&mv);
	*out = (struct powerd_battery){.mv = (uint16_t)mv, .raw_mv = (uint16_t)bat.mv, .fake = fakes_on(&fakes)};
	sgold_charge_status(out);
	out->loaded = pol.screen != POWERD_SCREEN_OFF || playing;
	if (!startup)
		sgold_low_add(&low_state, mv, out->loaded, out->charging, now);
	int volt = sgold_percent(mv);
	/* At boot the charge path is still off. Only a loaded cycle needs lift compensation. */
	if (!out->charging || plug_pct < 0)
		plug_pct = volt;
	out->capacity = (uint8_t)plug_pct;
	if (out->charging) {
		discharge = (struct sgold_discharge){0};
	} else {
		int median = low_state.n == SGOLD_LOW_WINDOW ? low_state.median : 0;
		volt = sgold_discharge_percent(&discharge, mv, median, out->loaded);
		if (low_state.low || low_state.empty)
			volt = sgold_percent(low_state.median);
	}
	struct display_in in = {.supplied = out->charging,
	        .gauge_pct = out->charging ? plug_pct : volt,
	        .l_pct = low ? sgold_percent(mv - sgold_charge_lift_mv()) : -1,
	        .volt_pct = volt};
	sgold_charge_display(&in);
	out->percent = (uint8_t)shown_update(&disp, &in, now);
	return 0;
}

static int32_t setting(int id) {
	return powerd_setting_get(id);
}

static void read_cfg(struct policy_cfg *cfg) {
	cfg->brightness = (uint8_t)setting(POWERD_SET_BRIGHTNESS);
	cfg->backlight_ms = (uint32_t)setting(POWERD_SET_BACKLIGHT_S) * 1000u;
	cfg->autolock_ms = (uint32_t)setting(POWERD_SET_AUTOLOCK_S) * 1000u;
}

static void backlight(bool fresh, uint32_t now) {
	unsigned int level = policy_level(&pol);
	int ret = pol.screen == POWERD_SCREEN_DIM ? display_backlight_dim(pol.dim_pwm)
	                                          : display_backlight_set(level);

	if (policy_backlight_result(&pol, ret, fresh, now))
		printf("powerd: backlight level=%u error %d%s\n", level, ret,
		        pol.bl_retry ? ", again" : "");
}

static void rest_panel(uint32_t now) {
	bool dark = main_screen && pol.screen == POWERD_SCREEN_OFF;
	if (!panel_rest_step(&rest, dark, display_reduced_after_ms(), now))
		return;
	int ret = display_reduced(rest.reduced);
	if (ret != -ENOTSUP)
		printf("powerd: panel %s %d\n", rest.reduced ? "reduced" : "full", ret);
}

/* On the loop's own wake-ups: up to LOOP_MS late. */
static void refresh_panel(uint32_t now) {
	static struct panel_refresh refresh;
	static int logged = 1;
	if (!panel_refresh_due(&refresh, display_refresh_ms(), now))
		return;
	int ret = display_refresh();
	if (ret != -EAGAIN && ret != logged)
		printf("powerd: panel registers %d\n", logged = ret);
}

/* A switch-off of powerd's own, or a restart: the UI shows it. */
static void announce(const char *reason, bool restart) {
	struct powerd_shutdown s = {.restart = restart};
	snprintf(s.reason, sizeof(s.reason), "%s", reason);
	printf("powerd: %s %s\n", restart ? "restart" : "shutdown", reason);
	fflush(stdout);
	bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_SHUTDOWN, &s, sizeof(s));
	usleep(SHUTDOWN_UI_MS * 1000u);
	watchdog_beat(wdt);
}

/* Before all that takes time or writes: the transmitter is the battery's heaviest load. */
static void radio_off(void) {
#ifdef FW89_TELEPHONY
	uint32_t from = powerd_now_ms();

	const bool radio = telephony_radio_on();
	/* Also when it is off: a DSP that hung may be starting it again. */
	int ret = telephony_radio_off(policy_detach_ms(&status.battery));
	if (!radio && ret != -EIO)
		return;
	printf("powerd: radio off %d in %u ms\n", ret, (unsigned)(powerd_now_ms() - from));
	fflush(stdout);
	watchdog_beat(wdt);
#endif
}

/* Everybody who writes files has ended: a copy's clean-up, a package's installation. */
static bool files_written(void) {
	bool all = unfinished_finish();
#ifndef FW89_RAMBOOT
	/* What a PC wrote can still be in RAM. */
	all &= storaged_usb_finish();
#endif
	return all;
}

/* The steps of a switch-off or a restart, up to what ends FW89. mark: a file for the next start, or
   NULL; 0 or a negative errno if it couldn't be left. */
static int wind_down(void (*last)(void) __attribute__((noreturn)), const char *mark) {
	off_limit_start(OFF_LIMIT_MS, last);
	power_charge_end(); /* no charge checks from here on */
	vibration_shutdown();
	radio_off();
#ifdef FW89_BLUETOOTH
	bluetooth_shutdown();
	watchdog_beat(wdt);
#endif
	/* Before the sync: a recording is saved first. */
	struct audiod_msg stop = {.u.value = AUDIOD_STOP_ALL};
	struct bus_msg reply;
	bus_call(bus, BUS_EP_AUDIOD, AUDIOD_REQ_STOP, &stop, sizeof(stop), &reply, STOP_TIMEOUT);
	watchdog_beat(wdt);
	for (unsigned i = 0; !files_written() && i < FILES_MS / 100; i++) {
		usleep(100000);
		watchdog_beat(wdt);
		off_limit_extend();
	}
	off_limit_extend();
	printf("powerd: sync\n");
	fflush(stdout);
	/* At powerd's priority on purpose: the phone is going off. */
	if (powerd_music_save(bus, MUSIC_SAVE_MS) < 0)
		printf("powerd: music queue not saved yet, going on\n");
#ifdef FW89_TELEPHONY
	telephony_channels_keep();
#endif
	if (powerd_io_flush(IO_FLUSH_MS) < 0)
		printf("powerd: charge log and settings not all written\n");
	platform_log_flush();
	int ret = mark ? powerd_leave_mark(mark) : 0;
	if (ret < 0)
		printf("powerd: restart mark failed %d\n", ret);
	sync();
	off_limit_last();
	return ret;
}

static void switch_off(void) {
	wind_down(power_off, NULL);
	power_off();
}

/* Asked for with a supply in, a switch-off ends in charge-only mode, as on SGOLD2 (doc/powerd.md). */
static _Noreturn void switch_off_requested(void) {
	bool charge = battery && status.mode == POWERD_MODE_NORMAL &&
	              status.battery.charge != POWERD_CHARGE_FAULT &&
	              sgold_charge_charger() != POWER_CHARGER_NONE;
#ifndef FW89_RAMBOOT
	/* No /data to leave the mark in: the start after the restart couldn't tell. */
	charge = charge && fw89_storage_state() != FW89_STORAGE_RAM;
#endif
	if (wind_down(power_off, charge ? POWERD_OFFLINE_MARK : NULL) < 0 || !charge)
		power_off();
	printf("powerd: supply in, restart into charge-only mode\n");
	fflush(stdout);
	power_restart();
}

static void set_mode(uint8_t mode) {
	pthread_mutex_lock(&mode_lock);
	status.mode = mode;
	pthread_cond_broadcast(&mode_cv);
	pthread_mutex_unlock(&mode_lock);
	pol.charge_mode = mode != POWERD_MODE_NORMAL;
	struct powerd_mode m = {.mode = mode};
	bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_MODE, &m, sizeof(m));
}

void powerd_wait_sound(void) {
	pthread_mutex_lock(&mode_lock);
	while (status.mode == POWERD_MODE_CHARGE)
		pthread_cond_wait(&mode_cv, &mode_lock);
	pthread_mutex_unlock(&mode_lock);
}

void powerd_wait_normal(void) {
	pthread_mutex_lock(&mode_lock);
	while (status.mode != POWERD_MODE_NORMAL)
		pthread_cond_wait(&mode_cv, &mode_lock);
	pthread_mutex_unlock(&mode_lock);
}

static struct powerd_update update;

void powerd_update_set(const struct powerd_update *u) {
	update = *u;
}

bool powerd_reads_battery(void) {
	return battery;
}

#ifndef FW89_RAMBOOT
static void run_update(void) {
	announce("update", true);
	wind_down(power_restart, POWERD_RESTART_MARK);
	updater_run(update.program, update.program_size, update.request, update.capacity, update.fd);
}

static _Noreturn void restart(void) {
	announce("request", true);
	wind_down(power_restart, POWERD_RESTART_MARK);
	power_restart();
}

/* Whether FW89 restarted itself. For a tester's log: whether that came as the reset, or ended
 * switched off. Where /data can't be written there is no mark, and only the status tells. */
static bool restarted(bool offline) {
	uint32_t reg;
	bool reset = power_was_reset(&reg), mark = unlink(POWERD_RESTART_MARK) == 0;
	if (mark || offline)
		printf("powerd: restart %s, reset status %08x%s\n",
		        reset ? "worked" : "FAILED: the phone went off and was switched on", (unsigned)reg,
		        offline ? ", for charge-only mode" : "");
	else
		printf("powerd: reset status %08x\n", (unsigned)reg);
	return mark || (reset && fw89_storage_state() == FW89_STORAGE_RAM);
}
#endif

static void apply(uint32_t act, uint32_t now) {
	if (act & POLICY_ACT_SCREEN) {
		struct powerd_screen s = {.state = pol.screen, .level = (uint8_t)policy_level(&pol)};
#ifdef CPU_SGOLD_DIVIDER
		cpu_screen_dark(pol.screen == POWERD_SCREEN_OFF);
#endif
		backlight(true, now);
		printf("powerd: screen %s level=%u\n", policy_screen_name(s.state), s.level);
		status.screen = s;
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_SCREEN, &s, sizeof(s));
#ifdef FW89_BLUETOOTH
		if (s.state == POWERD_SCREEN_ON)
			bluetooth_screen_on();
#endif
		powerd_io_tidy(s.state == POWERD_SCREEN_OFF && !playing);
	} else if (act & POLICY_ACT_BACKLIGHT) {
		backlight(false, now);
	}
	rest_panel(now); /* the light first, as the stocks */
	if (act & POLICY_ACT_AUTOLOCK) {
		printf("powerd: autolock\n");
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_AUTOLOCK, NULL, 0);
	}
	if (act & (POLICY_ACT_ALERT_LOW | POLICY_ACT_ALERT_EMPTY)) {
		struct powerd_alert a = {
		        .alert = act & POLICY_ACT_ALERT_EMPTY ? POWERD_ALERT_EMPTY : POWERD_ALERT_LOW,
		        .percent = status.battery.percent,
		        .seconds = POWERD_EMPTY_COUNTDOWN_S,
		};
		printf("powerd: alert %s percent=%u mv=%u\n", policy_alert_name(a.alert), a.percent,
		        status.battery.mv);
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_ALERT, &a, sizeof(a));
		apply(policy_activity(&pol, now), now);
	}
	fflush(stdout);
	if (act & POLICY_ACT_SHUTDOWN) {
		announce("battery-empty", false);
		switch_off();
	}
}

static void configure(uint32_t now) {
	struct policy_cfg cfg;
	read_cfg(&cfg);
	apply(policy_configure(&pol, &cfg, now), now);
}

static int set_setting(int id, int32_t value, uint32_t now) {
	int ret = powerd_setting_set(id, value);
	if (ret < 0)
		return ret;
	configure(now);
	return 0;
}

#ifdef FW89_DIAGNOSTICS
static int fake(int id, int32_t value) {
	if (!battery)
		return -ENODEV;
	if (id == POWERD_FAKE_EVENTS) {
		sgold_charge_events((uint32_t)value);
		return 0;
	}
	int ret = fakes_set(&fakes, id, value);
	if (ret == 0 && id == POWERD_FAKE_MV) {
		low_state = (struct sgold_low){0};
		discharge = (struct sgold_discharge){0};
	}
	resample |= ret == 0;
	return ret;
}
#endif

/* As powerd.c's: the stock's keypad light under the slider (doc/hw/sl65-slider.md fact 15). */
static void slider(bool closed, uint32_t now) {
	struct platform_board_device dev;
	platform_board_device(&dev);
	if (!dev.slider)
		return;
	printf("powerd: slider %s\n", closed ? "closed" : "open");
	int ret = display_keypad_light(!closed);
	if (ret < 0) {
		printf("powerd: keypad light error %d\n", ret);
		backlight(true, now);
	}
	if (!closed)
		apply(policy_activity(&pol, now), now);
}

static void request(struct bus_msg *msg, int len, uint32_t now) {
	bool answer = msg->h.kind == BUS_K_REQUEST || msg->h.kind == BUS_K_CALL;
	struct powerd_req req = {0};
	int ret = 0;

	if (!answer && msg->h.kind != BUS_K_SEND)
		return;
	if (len >= (int)sizeof(req))
		memcpy(&req, msg->data, sizeof(req));
	switch (msg->h.type) {
		case POWERD_REQ_POWEROFF:
			if (answer)
				bus_reply(bus, msg, 0, NULL, 0);
			switch_off_requested();
#ifndef FW89_RAMBOOT
		case POWERD_REQ_RESTART:
			if (answer)
				bus_reply(bus, msg, 0, NULL, 0);
			restart();
		case POWERD_REQ_UPDATE:
			if (!update.program)
				ret = -EINVAL;
			else if (battery && (!policy_update_allowed(&status.battery) ||
			                    (!status.battery.charging &&
			                            status.battery.capacity < POWERD_UPDATE_PERCENT)))
				ret = -EAGAIN;
			else {
				if (answer)
					bus_reply(bus, msg, 0, NULL, 0);
				run_update();
			}
			break;
#endif
		case POWERD_REQ_STATUS: {
			struct powerd_status fresh = status;
			fresh.inhibit = pol.inhibit;
			fresh.backlight_s = (uint16_t)(pol.cfg.backlight_ms / 1000u);
			fresh.autolock_s = (uint16_t)(pol.cfg.autolock_ms / 1000u);
			fresh.brightness = pol.cfg.brightness;
			/* The monitor's last sample (every SAMPLE_MS): the level shown has its state there. */
			ret = battery ? 0 : -ENODEV;
			if (answer)
				bus_reply(bus, msg, ret, &fresh, sizeof(fresh));
			return;
		}
		case POWERD_REQ_VIBRATE:
			if (len != (int)sizeof(req))
				ret = -EINVAL;
			else
				ret = vibration_request(msg->h.sender, req.id, req.value,
				        battery && status.mode != POWERD_MODE_CHARGE &&
				                status.battery.alert != POWERD_ALERT_EMPTY,
				        fakes_charger(&fakes) != POWER_CHARGER_NONE || accessory_vibra_locked());
			if (ret >= 0) {
				req.value = ret;
				ret = 0;
			}
			break;
		case POWERD_REQ_PATTERNS: {
			int ring;
			req.value = (int32_t)vibration_offered(platform_board_name(), &ring);
			req.id = ring;
			ret = 0;
			break;
		}
		case POWERD_REQ_ACTIVITY:
			apply(policy_activity(&pol, now), now);
			break;
		case POWERD_REQ_SCREEN_OFF:
			apply(policy_screen_off_in(&pol, req.value > 0 ? (uint32_t)req.value : 0, now), now);
			break;
		case POWERD_REQ_MAIN:
			main_screen = req.value != 0;
			rest_panel(now);
			break;
		case POWERD_REQ_SLIDER:
			slider(req.value != 0, now);
			break;
		case POWERD_REQ_INHIBIT:
			apply(policy_inhibit(&pol, req.value != 0, now), now);
			break;
		case POWERD_REQ_GET:
			req.value = setting(req.id);
			if (answer)
				bus_reply(bus, msg, 0, &req, sizeof(req));
			return;
		case POWERD_REQ_SET:
			ret = set_setting(req.id, req.value, now);
			break;
		case POWERD_REQ_UNSAVED:
			configure(now);
			bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_UNSAVED, &req, sizeof(req));
			break;
		case POWERD_REQ_SWITCH_ON:
			if (status.mode != POWERD_MODE_NORMAL) {
				printf("powerd: switch on\n");
				set_mode(POWERD_MODE_NORMAL);
			}
			apply(policy_activity(&pol, now), now);
			break;
		case POWERD_REQ_ALARM:
			if (req.value && status.mode == POWERD_MODE_CHARGE) {
				printf("powerd: alarm rings\n");
				set_mode(POWERD_MODE_ALARM);
			} else if (!req.value && status.mode == POWERD_MODE_ALARM) {
				printf("powerd: alarm over\n");
				if (sgold_charge_charger() == POWER_CHARGER_NONE) {
					announce("alarm", false);
					switch_off();
				}
				set_mode(POWERD_MODE_CHARGE);
			}
			break;
#ifdef FW89_DIAGNOSTICS
		case POWERD_REQ_FAKE:
			ret = fake(req.id, req.value);
			break;
#endif
		default:
			ret = -ENOTSUP;
			break;
	}
	if (answer)
		bus_reply(bus, msg, ret, &req, sizeof(req));
}

static void *monitor(void *arg) {
	(void)arg;
	uint32_t last = powerd_now_ms(), published = last;
	for (;;) {
		watchdog_beat(wdt);
		uint32_t now = powerd_now_ms();
		bool charge = battery && sgold_charge_poll(now, status.battery.raw_mv);
		if (battery && status.mode == POWERD_MODE_CHARGE &&
		        sgold_charge_charger() == POWER_CHARGER_NONE) {
			announce("charger-removed", false); /* doc/hw/sgold-s66-power.md fact S5 */
			switch_off();
		}
		if (battery && (charge || resample || now - last >= SAMPLE_MS)) {
			charge |= resample;
			resample = false;
			last = now;
			uint16_t mv = status.battery.mv;
			uint8_t alert = status.battery.alert, percent = status.battery.percent;
			uint32_t act = 0;
			int ret = sample(&status.battery, now, false);
			if (ret == 0)
				act = policy_battery(&pol, sgold_low_level(&low_state), low_state.empty,
				        status.battery.charging, now);
			status.battery.alert = pol.alert;
			if (ret == 0 && (charge || alert != pol.alert || status.battery.mv != mv ||
			                       status.battery.percent != percent || now - published >= PUBLISH_MS)) {
				bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_BATTERY, &status.battery,
				        sizeof(status.battery));
				published = now;
			}
			if (ret == 0 && light_follows(status.battery.mv) && pol.screen != POWERD_SCREEN_OFF)
				backlight(true, now);
			apply(act, now);
			sleep_follows(now);
		}
		apply(policy_tick(&pol, now), now);
		refresh_panel(now);
		uint32_t wait = battery ? SAMPLE_MS - (now - last) : SAMPLE_MS;
		uint32_t timer = policy_wait_ms(&pol, now);
		if (timer < wait)
			wait = timer;
		if (battery && wait > LOOP_MS)
			wait = LOOP_MS;
		timer = sgold_charge_wait_ms(now);
		if (timer < wait)
			wait = timer;
		struct bus_msg msg;
		int len = bus_recv(bus, &msg, (int)wait);
		if (len >= (int)sizeof(struct audiod_status) && msg.h.kind == BUS_K_EVENT &&
		        msg.h.type == AUDIOD_EVT_STATE) {
			struct audiod_status st;
			memcpy(&st, msg.data, sizeof(st));
			playing = st.state == AUDIOD_PLAYING;
		} else if (len >= 1 && msg.h.kind == BUS_K_EVENT && msg.h.type == TELEPHONY_EVT_CALL) {
			uint8_t st = msg.data[0]; /* struct telephony_call's state */
			sgold_charge_call(st != TELEPHONY_CALL_NONE && st != TELEPHONY_CALL_ENDED);
		} else if (len >= 0)
			request(&msg, len, powerd_now_ms());
	}
	return NULL;
}

/* The mode the stocks' own decision gives (doc/hw/sgold-s66-power.md, "The start"). Below 0: off. */
static int start_mode(uint8_t reason, bool offline) {
	if (!battery)
		return POWERD_MODE_NORMAL;
	bool supply = sgold_charge_charger() != POWER_CHARGER_NONE;
	int mv = status.battery.raw_mv;
	int min_mv = policy_start_min((enum power_start)reason, SGOLD_START_MIN_MV, SGOLD_CUTOFF_MV);
	int mode = policy_start_mode((enum power_start)reason, supply, mv, min_mv);
	if (mode < 0 && reason != POWER_START_CHARGER) {
		/* The stock decides on a cycle's mean, so one bad reading isn't a switch-off. */
		struct sgold_low low = {0};
		for (unsigned int i = 0; i < 2 * SGOLD_LOW_WINDOW && low.n < SGOLD_LOW_WINDOW; i++) {
			struct power_battery bat;
			usleep(START_CONFIRM_MS * 1000u);
			watchdog_beat(wdt);
			if (read_battery(&bat) == 0)
				sgold_low_add(&low, bat.mv, true, false, powerd_now_ms());
		}
		mv = low.median;
		printf("powerd: low at start, median=%d\n", mv);
		mode = policy_start_mode((enum power_start)reason, supply, mv, min_mv);
	}
	printf("powerd: start mode=%s reason=%s mv=%d charger=%s%s\n", policy_mode_name(mode),
	        power_start_name((enum power_start)reason), mv, power_charger_name(sgold_charge_charger()),
	        offline ? " after a switch-off with it in" : "");
	fflush(stdout);
	return mode;
}

static int start(bool setup) {
	/* A board without a battery reading (power_init -ENODEV) still gets the screen policy. */
	int ret = power_init();
	enum power_start reason = power_start_reason();
	battery = ret == 0;
	shown_init(&disp);
#ifdef FW89_DIAGNOSTICS
	if (fakes_cfg(&fakes))
		reason = POWER_START_CHARGER;
#endif
	if (battery) {
		sgold_gauge_use(power_level_mv());
		int r = sgold_charge_init(&fakes);
		if (r < 0)
			printf("powerd: charging failed to start %d\n", r);
		ret = sample(&status.battery, powerd_now_ms(), true);
	}
	if (ret < 0 && ret != -ENODEV)
		return ret;
	int vibra = vibration_start(platform_board_name());
	if (vibra)
		printf("powerd: no vibration thread: %d\n", vibra);
	bus = bus_open(BUS_EP_POWERD, 0);
	if (!bus)
		return -errno;
	if (battery)
		bus_subscribe(bus, BUS_TOPIC_PLAYBACK);
	if (battery)
		bus_subscribe(bus, BUS_TOPIC_TELEPHONY);
	bool offline = false, restart = false;
#ifndef FW89_RAMBOOT
	offline = unlink(POWERD_OFFLINE_MARK) == 0;
	restart = restarted(offline);
#endif
	status.start = (uint8_t)policy_start_reason(reason, offline, restart);
	powerd_io_start(bus);
	sleep_history();
	struct policy_cfg cfg;
	read_cfg(&cfg);
	policy_init(&pol, &cfg, powerd_now_ms());
	if (battery) {
		light_follows(status.battery.mv);
		printf("powerd: S66 battery mv=%u percent=%u\n", status.battery.mv, status.battery.percent);
	} else
		printf("powerd: no battery reading on this board, screen policy only\n");
	wdt = watchdog_register("powerd", WDT_TIMEOUT_MS);
	int mode = setup ? POWERD_MODE_NORMAL : start_mode(status.start, offline);
	if (mode < 0) {
		printf("powerd: shutdown %s\n",
		        status.start == POWER_START_CHARGER ? "charger-removed" : "battery-low-at-start");
		switch_off();
	}
	status.mode = (uint8_t)mode;
	pol.charge_mode = mode != POWERD_MODE_NORMAL;
	ret = powerd_thread("powerd", POWERD_PRIORITY, 8192, monitor);
	if (ret != 0) {
		bus_close(bus);
		return -ret;
	}
	return mode;
}

int powerd_start(void) {
	return start(false);
}

int powerd_start_setup(void) {
	return start(true);
}
