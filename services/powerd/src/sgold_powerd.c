/* SPDX-License-Identifier: MIT */
/*
 * SGOLD powerd: the battery monitor (S66, S65 and CX70, sgold_battery.c), charging on the boards that
 * charge (sgold_charge.c) and the backlight's timeout (core.h's policy). No alerts or automatic
 * shutdown yet. The UI's first activity, after its first frame, lights the screen; keys keep it
 * lit; the timeout dims and fades it, then turns it off, at the brightness setting's PWM
 * (doc/hw/backlight.md facts 9, 10).
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <platform/display.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/power.h>
#include <platform/watchdog.h>
#include <powerd/powerd.h>

#include "core.h"
#include "io.h"
#include "power_settings.h"
#include "sgold_charge.h"
#include "sgold_gauge.h"

#define SAMPLE_MS  2000u
#define WDT_TIMEOUT_MS 10000u /* as powerd.c: the loop wakes at least every SAMPLE_MS */
#define PUBLISH_MS 60000u
#define LOOP_MS    500u /* the charger's events */
#define IO_FLUSH_MS 2000u /* the writer's queue before the switch-off's sync */

static struct powerd_status status = {
        .screen.state = POWERD_SCREEN_OFF, .mode = POWERD_MODE_NORMAL};
static struct bus *bus;
static struct policy pol;
static bool battery;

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
	struct display_in in = {.supplied = out->charging,
	        .l_pct = low ? s66_percent(mv - DISPLAY_LIFT_MV) : -1,
	        .volt_pct = volt};
	sgold_charge_display(&in);
	/* A steady current (USB power) lifts the voltage by a known amount, unlike the pulses: the
	   level follows it up, so one taken from a loaded battery at the plug isn't held for hours. */
	if (out->charging && in.state == POWERD_CHARGE_ACTIVE && in.path == POWERD_PATH_STEPPED &&
	        in.l_pct > plug_pct)
		plug_pct = in.l_pct;
	int gauge = out->charging ? plug_pct : volt;
	in.gauge_pct = gauge;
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

static void apply(uint32_t act, uint32_t now) {
	if (act & POLICY_ACT_SCREEN) {
		struct powerd_screen s = {.state = pol.screen, .level = (uint8_t)policy_level(&pol)};
		backlight(true, now);
		printf("powerd: screen %s level=%u\n", policy_screen_name(s.state), s.level);
		status.screen = s;
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_SCREEN, &s, sizeof(s));
	} else if (act & POLICY_ACT_BACKLIGHT) {
		backlight(false, now);
	}
	if (act & POLICY_ACT_AUTOLOCK) {
		printf("powerd: autolock\n");
		bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_AUTOLOCK, NULL, 0);
	}
	fflush(stdout);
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
			printf("powerd: sync\n");
			fflush(stdout);
			/* At powerd's priority on purpose: the phone is going off. */
			if (powerd_io_flush(IO_FLUSH_MS) < 0)
				printf("powerd: charge log and settings not all written\n");
			platform_log_flush();
			sync();
			power_off();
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
		case POWERD_REQ_ACTIVITY:
			apply(policy_activity(&pol, now), now);
			break;
		case POWERD_REQ_SCREEN_OFF:
			apply(policy_screen_off_in(&pol, req.value > 0 ? (uint32_t)req.value : 0, now), now);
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
		bus_reply(bus, msg, ret, NULL, 0);
}

static int wdt = -1;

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
			if (sample(&status.battery, now) == 0 &&
			        (charge || status.battery.mv != mv || now - published >= PUBLISH_MS)) {
				bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_BATTERY, &status.battery,
				        sizeof(status.battery));
				published = now;
			}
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
		if (len >= 0)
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
	bus = bus_open(BUS_EP_POWERD, 0);
	if (!bus)
		return -errno;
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
