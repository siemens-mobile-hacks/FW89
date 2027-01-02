/* SPDX-License-Identifier: MIT */
/*
 * Test settings and the status bar's inputs.
 *
 * Test settings (debug builds; fw89-test.cfg lines or "fw89 test-cfg KEY=VALUE ..."):
 *   trace=0|1        print "ui: key ...", "ui: shown ..." lines (test/emu/uidemo.py reads them),
 *                    "ui: battery N [charging]", "ui: autolock" and "ui: key woke the screen"
 *                    (test/emu/powerd_test.py)
 *   noanim=0|1       no marquee, no blinking cursor, no boot screen
 *   hold=0|1         toasts, the HUD, the lock hint, multi-tap letters and the boot screen stay
 *                    until a key; the battery-empty countdown stands still; the shutdown
 *                    screen doesn't switch the phone off
 *   clock=HH:MM      fixed clock ("off" for the real one)
 *   date=YYYY-MM-DD  fixed date
 *   lang=en|ru       interface language
 *   theme=dark|light FW89's own colours (Settings has the other schemes)
 *   build=fixed|real the commit and build date fixed (About's goldens), or real
 *   free=fixed|real  fw89_fs_space gives half of each volume as free (Files' and the switcher's
 *                    goldens: logs written meanwhile moved the figure), or the real figure
 *   audio.*          ignored: audiod's (services/audiod/src/out_dsp.c)
 * Status ("fw89 ui-status KEY=VALUE ..."; batt and charging override powerd's from then on,
 * card storaged's until its next event, play until audiod publishes playback):
 *   batt=0..100|unknown  mv=1..9999 (its voltage)  charging=0|1  card=0|1  play=none|paused|playing  locked=0|1  h24=0|1
 *   message=0|1  a message came since Messages was opened
 *   msgfull=0|1  a message waits for room in the mailbox
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/settings.h>

#include "../sdk/alarm_time.h"
#include "../sdk/clock.h"
#include "../sdk/zone.h"
#include "ui/core.h"

struct ui_test_cfg ui_test = {.clock_min = -1};
struct ui_status ui_status = {
        .battery = 100, .playing = -1, .h24 = true, .battery_percent = FW89_BATTERY_PERCENT_INSIDE_ICON};

static bool parse_bool(const char *v, bool *out) {
	if (!strcmp(v, "1") || !strcmp(v, "on") || !strcmp(v, "yes"))
		*out = true;
	else if (!strcmp(v, "0") || !strcmp(v, "off") || !strcmp(v, "no"))
		*out = false;
	else
		return false;
	return true;
}

static bool parse_int(const char *v, int lo, int hi, int *out) {
	char *end;
	long n = strtol(v, &end, 10);
	if (end == v || *end || n < lo || n > hi)
		return false;
	*out = (int)n;
	return true;
}

static bool set_test(const char *k, const char *v) {
	int h, m;
	/* audiod reads its own keys from the same files (services/audiod/src/out_dsp.c). */
	if (!strncmp(k, "audio.", 6))
		return true;
	if (!strcmp(k, "trace"))
		return parse_bool(v, &ui_test.trace);
	if (!strcmp(k, "noanim"))
		return parse_bool(v, &ui_test.noanim);
	if (!strcmp(k, "hold"))
		return parse_bool(v, &ui_test.hold);
	if (!strcmp(k, "clock")) {
		if (!strcmp(v, "off")) {
			ui_test.clock_min = -1;
			return true;
		}
		char hh[3] = {0}, mm[3] = {0};
		if (strlen(v) != 5 || v[2] != ':')
			return false;
		memcpy(hh, v, 2);
		memcpy(mm, v + 3, 2);
		if (!parse_int(hh, 0, 23, &h) || !parse_int(mm, 0, 59, &m))
			return false;
		ui_test.clock_min = h * 60 + m;
		return true;
	}
	if (!strcmp(k, "date")) {
		char y[5] = {0}, mo[3] = {0}, d[3] = {0};
		int yy, mmo, dd;
		if (strlen(v) != 10 || v[4] != '-' || v[7] != '-')
			return false;
		memcpy(y, v, 4);
		memcpy(mo, v + 5, 2);
		memcpy(d, v + 8, 2);
		if (!parse_int(y, 1970, 2100, &yy) || !parse_int(mo, 1, 12, &mmo) ||
		        !parse_int(d, 1, 31, &dd))
			return false;
		ui_test.year = yy;
		ui_test.mon = mmo - 1;
		ui_test.mday = dd;
		return true;
	}
	if (!strcmp(k, "lang")) {
		for (int i = 0; i < UI_LANG_COUNT; i++) {
			if (!strcmp(v, ui_lang_codes[i])) {
				ui_lang_set((enum ui_lang)i);
				return true;
			}
		}
		return false;
	}
	if (!strcmp(k, "build")) {
		if (strcmp(v, "fixed") && strcmp(v, "real"))
			return false;
		ui_test.build_fixed = !strcmp(v, "fixed");
		return true;
	}
	if (!strcmp(k, "free")) {
		if (strcmp(v, "fixed") && strcmp(v, "real"))
			return false;
		ui_test.free_fixed = !strcmp(v, "fixed");
		return true;
	}
	if (!strcmp(k, "theme")) {
		if (!strcmp(v, "dark"))
			ui_theme_show("builtin.fw89/dark");
		else if (!strcmp(v, "light"))
			ui_theme_show("builtin.fw89/light");
		else
			return false;
		return true;
	}
	return false;
}

static bool set_status(const char *k, const char *v) {
	int n;
	if (!strcmp(k, "batt")) {
		if (!strcmp(v, "unknown"))
			n = FW89_BATTERY_UNKNOWN;
		else if (!parse_int(v, 0, 100, &n))
			return false;
		ui_status.battery = (uint8_t)n;
		ui_power.batt_override = true;
		return true;
	}
	if (!strcmp(k, "mv")) {
		if (!parse_int(v, 1, 9999, &n))
			return false;
		ui_power.mv = (uint16_t)n;
		ui_power.mv_override = true;
		return true;
	}
	if (!strcmp(k, "percent")) { /* enum fw89_battery_percent_place */
		if (!parse_int(v, FW89_BATTERY_PERCENT_HIDDEN, FW89_BATTERY_PERCENT_INSIDE_ICON, &n))
			return false;
		ui_status.battery_percent = (uint8_t)n;
		return true;
	}
	if (!strcmp(k, "charging")) {
		ui_power.batt_override = true;
		return parse_bool(v, &ui_status.charging);
	}
	if (!strcmp(k, "alarm-mode"))
		return parse_bool(v, &ui_power.alarm_mode);
	if (!strcmp(k, "card"))
		return parse_bool(v, &ui_status.card);
	if (!strcmp(k, "locked"))
		return parse_bool(v, &ui_status.locked);
	if (!strcmp(k, "usb"))
		return parse_bool(v, &ui_status.usb);
	if (!strcmp(k, "message"))
		return parse_bool(v, &ui_status.message);
	if (!strcmp(k, "msgfull"))
		return parse_bool(v, &ui_status.message_full);
	if (!strcmp(k, "voicemail"))
		return parse_bool(v, &ui_status.voicemail);
	if (!strcmp(k, "h24"))
		return parse_bool(v, &ui_status.h24);
	if (!strcmp(k, "signal")) {
		char *end;

		ui_status.signal = (uint8_t)strtoul(v, &end, 10);
		return *end == '\0' && ui_status.signal <= 4;
	}
	if (!strcmp(k, "registration")) {
		/* enum fw89_registration: off, searching, unregistered, registered, roaming, PIN
		 * required, GSM turned off. */
		static const char *const names[] = {"off", "searching", "unregistered", "registered",
		                                    "roaming", "pin", "gsm-off"};
		for (uint8_t i = 0; i < 7; i++) {
			if (!strcmp(v, names[i])) {
				ui_status.gsm = true;
				ui_status.registration = i;
				return true;
			}
		}
		return false;
	}
	if (!strcmp(k, "limit")) {
		static const char *const names[] = {"none", "registering", "failed", "no-transmit"};
		for (uint8_t i = 0; i < 4; i++) {
			if (!strcmp(v, names[i])) {
				ui_status.limit = i;
				return true;
			}
		}
		return false;
	}
	if (!strcmp(k, "operator")) {
		if (strlen(v) >= sizeof(ui_status.operator))
			return false;
		strcpy(ui_status.operator, v);
		snprintf(ui_status.network, sizeof(ui_status.network), "%s", v);
		return true;
	}
	/* A _ stands for a space. */
	if (!strcmp(k, "network") || !strcmp(k, "provider")) {
		char *to = *k == 'n' ? ui_status.network : ui_status.provider;
		if (strlen(v) >= sizeof(ui_status.network))
			return false;
		strcpy(to, v);
		for (; *to; to++)
			if (*to == '_')
				*to = ' ';
		return true;
	}
	if (ui_call_status_set(k, v))
		return true;
	if (!strcmp(k, "play")) {
		if (!strcmp(v, "none"))
			ui_status.playing = -1;
		else if (!strcmp(v, "paused"))
			ui_status.playing = 0;
		else if (!strcmp(v, "playing"))
			ui_status.playing = 1;
		else
			return false;
		return true;
	}
	return false;
}

static int apply(int argc, char *argv[], const char **bad, bool (*set)(const char *, const char *)) {
	for (int i = 0; i < argc; i++) {
		char kv[64];
		char *eq;
		strncpy(kv, argv[i], sizeof(kv) - 1);
		kv[sizeof(kv) - 1] = '\0';
		eq = strchr(kv, '=');
		if (!eq) {
			*bad = argv[i];
			return -1;
		}
		*eq = '\0';
		if (!set(kv, eq + 1)) {
			*bad = argv[i];
			return -1;
		}
	}
	return 0;
}

int ui_test_set(int argc, char *argv[], const char **bad) {
	return apply(argc, argv, bad, set_test);
}

int ui_status_set(int argc, char *argv[], const char **bad) {
	return apply(argc, argv, bad, set_status);
}

uint32_t ui_next_minute_ms(void) {
	if (ui_test.clock_min >= 0)
		return UI_TICK_NONE;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return 60000u - (uint32_t)(ts.tv_sec % 60) * 1000u - (uint32_t)(ts.tv_nsec / 1000000);
}

int ui_zone_offset(int64_t utc_min) {
	return zone_offset(&ui_status.zone, utc_min);
}

int64_t ui_zone_utc(int64_t local_min) {
	return alarm_utc(local_min, ui_zone_offset);
}

int64_t ui_utc_min(void) {
	struct tm day = {.tm_year = ui_test.year - 1900,
	        .tm_mon = ui_test.mon,
	        .tm_mday = ui_test.mday,
	        .tm_hour = 12};
	return (ui_test.year ? timegm(&day) : time(NULL)) / 60;
}

void ui_zone_tick(void) {
	if (zone_follow(&ui_status.zone, ui_utc_min())) {
		printf("clock: zone %d by its region\n", ui_status.zone.min);
		ui_clock_zone_changed();
		ui_setting_event(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES);
		ui_status_changed();
	}
}

void ui_now(int *hour, int *min, int *wday, int *mday, int *mon, int *year) {
	time_t t = time(NULL);
	t += (time_t)ui_zone_offset(t / 60) * 60;
	struct tm tm;
	gmtime_r(&t, &tm);
	if (ui_test.clock_min >= 0) {
		tm.tm_hour = ui_test.clock_min / 60;
		tm.tm_min = ui_test.clock_min % 60;
	}
	if (ui_test.year) {
		tm.tm_year = ui_test.year - 1900;
		tm.tm_mon = ui_test.mon;
		tm.tm_mday = ui_test.mday;
		tm.tm_hour = 12;
		time_t day = mktime(&tm);
		struct tm d;
		gmtime_r(&day, &d);
		tm.tm_wday = d.tm_wday;
		if (ui_test.clock_min >= 0) {
			tm.tm_hour = ui_test.clock_min / 60;
			tm.tm_min = ui_test.clock_min % 60;
		}
	}
	*hour = tm.tm_hour;
	*min = tm.tm_min;
	*wday = tm.tm_wday;
	*mday = tm.tm_mday;
	*mon = tm.tm_mon;
	*year = tm.tm_year + 1900;
}

uint32_t ui_ms(void) {
	return lv_tick_get();
}
