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
#include <platform/board.h>
#include <platform/display.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/power.h>
#include <platform/updater.h>
#include <platform/watchdog.h>
#include <powerd/off_limit.h>
#include <powerd/powerd.h>
#include <telephony/telephony.h>

#include "core.h"
#include "vibration.h"
#include "io.h"
#include "power_settings.h"
#include "sgold_charge.h"
#include "sgold_gauge.h"
#include "sgold_low.h"

#define SAMPLE_MS  2000u
#define WDT_TIMEOUT_MS 10000u /* as powerd.c: the loop wakes at least every SAMPLE_MS */
#define PUBLISH_MS 60000u
#define LOOP_MS    500u /* the charger's events */
#define IO_FLUSH_MS 6000u /* as powerd.c */
#define SHUTDOWN_UI_MS 1000u /* as powerd.c */
#define MUSIC_SAVE_MS 8000 /* as powerd.c */
#define STOP_TIMEOUT 2500 /* audiod's stop, a recording's last write in it */

static struct powerd_status status = {
        .screen.state = POWERD_SCREEN_OFF, .mode = POWERD_MODE_NORMAL};
static struct bus *bus;
static struct policy pol;
static bool battery;
static bool playing;
static struct sgold_low low_state;
static int wdt = -1;

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static struct charge_display disp;
static int plug_pct = -1; /* the level when the supply came, held while it charges */

/* With a supply in, the voltage is the AMC cycle's L, as the stock's gauge's (charging.md fact
   40); while it charges the level is the plug-in one, as the stock's (battery.md facts 42, 43),
   and the level shown rises from it (D121, amendment). */
static int sample(struct powerd_battery *out, uint32_t now) {
	struct power_battery bat;
	int ret = power_battery_read(&bat);
	if (ret < 0)
		return ret;
	int mv = bat.mv;
	bool low = sgold_charge_low(&mv);
	*out = (struct powerd_battery){.mv = (uint16_t)mv, .raw_mv = (uint16_t)bat.mv};
	sgold_charge_status(out);
	int volt = s66_percent(mv);
	if (!out->charging || plug_pct < 0)
		plug_pct = out->charging ? s66_percent(mv - DISPLAY_LIFT_MV) : volt;
	int gauge = out->charging ? plug_pct : volt;
	struct display_in in = {.supplied = out->charging,
	        .gauge_pct = gauge,
	        .l_pct = low ? s66_percent(mv - DISPLAY_LIFT_MV) : -1,
	        .volt_pct = volt};
	sgold_charge_display(&in);
	out->capacity = (uint8_t)gauge;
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
	uint32_t from = now_ms();

	if (!telephony_radio_on())
		return;
	int ret = telephony_radio_off(policy_detach_ms(&status.battery));
	printf("powerd: radio off %d in %u ms\n", ret, (unsigned)(now_ms() - from));
	fflush(stdout);
	watchdog_beat(wdt);
#endif
}

/* The steps of a switch-off or a restart, up to what ends FW89. */
static void wind_down(void (*last)(void) __attribute__((noreturn)), bool restart) {
	off_limit_start(OFF_LIMIT_MS, last);
	power_charge_end(); /* no charge checks from here on */
	vibration_shutdown();
	radio_off();
	/* Before the sync: a recording is saved first. */
	struct audiod_msg stop = {.u.value = AUDIOD_STOP_ALL};
	struct bus_msg reply;
	bus_call(bus, BUS_EP_AUDIOD, AUDIOD_REQ_STOP, &stop, sizeof(stop), &reply, STOP_TIMEOUT);
	watchdog_beat(wdt);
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
	if (restart) {
		int ret = powerd_leave_mark(POWERD_RESTART_MARK);
		if (ret < 0)
			printf("powerd: restart mark failed %d\n", ret);
	}
	sync();
	off_limit_last();
}

static void switch_off(void) {
	wind_down(power_off, false);
	power_off();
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
	wind_down(power_restart, true);
	updater_run(update.program, update.program_size, update.request, update.capacity, update.fd);
}

static _Noreturn void restart(void) {
	announce("request", true);
	wind_down(power_restart, true);
	power_restart();
}

/* For a tester's log: whether the restart asked for came as the reset, or ended switched off. Where
 * /data can't be written (the SK65, a Spansion CF75) there is no mark, and only the status tells. */
static void log_restart(void) {
	uint32_t status;
	bool reset = power_was_reset(&status);
	if (unlink(POWERD_RESTART_MARK) == 0)
		printf("powerd: restart %s, reset status %08x\n",
		        reset ? "worked" : "FAILED: the phone went off and was switched on",
		        (unsigned)status);
	else
		printf("powerd: reset status %08x\n", (unsigned)status);
}
#endif

static void apply(uint32_t act, uint32_t now) {
	if (act & POLICY_ACT_SCREEN) {
		struct powerd_screen s = {.state = pol.screen, .level = (uint8_t)policy_level(&pol)};
		backlight(true, now);
		printf("powerd: screen %s level=%u\n", policy_screen_name(s.state), s.level);
		status.screen = s;
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_SCREEN, &s, sizeof(s));
		powerd_io_tidy(s.state == POWERD_SCREEN_OFF && !playing);
	} else if (act & POLICY_ACT_BACKLIGHT) {
		backlight(false, now);
	}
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

static int set_setting(int id, int32_t value, uint32_t now) {
	int ret = powerd_setting_set(id, value);
	if (ret < 0)
		return ret;
	struct policy_cfg cfg;
	read_cfg(&cfg);
	apply(policy_configure(&pol, &cfg, now), now);
	return 0;
}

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
			switch_off();
			return;
#ifndef FW89_RAMBOOT
		case POWERD_REQ_RESTART:
			if (answer)
				bus_reply(bus, msg, 0, NULL, 0);
			restart();
		case POWERD_REQ_UPDATE:
			if (!update.program)
				ret = -EINVAL;
			else if (battery && !policy_update_allowed(&status.battery))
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
				ret = vibration_request(msg->h.sender, req.id, req.value, battery,
				        power_charger() != POWER_CHARGER_NONE);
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
		default:
			ret = -ENOTSUP;
			break;
	}
	if (answer)
		bus_reply(bus, msg, ret, &req, sizeof(req));
}

static void *monitor(void *arg) {
	(void)arg;
	uint32_t last = now_ms(), published = last;
	for (;;) {
		watchdog_beat(wdt);
		uint32_t now = now_ms();
		bool charge = battery && sgold_charge_poll(now, status.battery.raw_mv);
		if (battery && (charge || now - last >= SAMPLE_MS)) {
			last = now;
			uint16_t mv = status.battery.mv;
			uint8_t alert = status.battery.alert;
			uint32_t act = 0;
			int ret = sample(&status.battery, now);
			if (ret == 0) {
				bool loaded = pol.screen != POWERD_SCREEN_OFF || playing;
				sgold_low_add(&low_state, status.battery.mv, loaded, status.battery.charging, now);
				act = policy_battery(&pol, sgold_low_level(&low_state), low_state.empty,
				        status.battery.charging, now);
				status.battery.loaded = loaded;
			}
			status.battery.alert = pol.alert;
			if (ret == 0 &&
			        (charge || alert != pol.alert || status.battery.mv != mv || now - published >= PUBLISH_MS)) {
				bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_BATTERY, &status.battery,
				        sizeof(status.battery));
				published = now;
			}
			apply(act, now);
		}
		apply(policy_tick(&pol, now), now);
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
			request(&msg, len, now_ms());
	}
	return NULL;
}

int powerd_start(void) {
	/* A board without a battery reading (power_init -ENODEV) still gets the screen policy. */
	int ret = power_init();
	battery = ret == 0;
	shown_init(&disp);
	if (battery) {
		int r = sgold_charge_init();
		if (r < 0)
			printf("powerd: charging failed to start %d\n", r);
		ret = sample(&status.battery, now_ms());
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
#ifndef FW89_RAMBOOT
	log_restart();
#endif
	powerd_io_start(bus);
	struct policy_cfg cfg;
	read_cfg(&cfg);
	policy_init(&pol, &cfg, now_ms());
	if (battery)
		printf("powerd: S66 battery mv=%u percent=%u\n", status.battery.mv, status.battery.percent);
	else
		printf("powerd: no battery reading on this board, screen policy only\n");
	wdt = watchdog_register("powerd", WDT_TIMEOUT_MS);
	ret = powerd_thread("powerd", POWERD_PRIORITY, 8192, monitor);
	if (ret != 0) {
		bus_close(bus);
		return -ret;
	}
	return POWERD_MODE_NORMAL;
}
