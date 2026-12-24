/* SPDX-License-Identifier: MIT */
/*
 * The alarms (fw89/alarm.h; doc/ui/README.md, "Alarm"): their file, when they are due, and the one
 * that rings.
 */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fw89/alarm.h>
#include <fw89/audio.h>
#include <fw89/fs.h>
#include <fw89/ui.h>

#include "alarm_time.h"
#include "ui/core.h"
#include "ui/sounds.h"

#define LATE_MIN      10 /* the clock moved by more: it was set, and what it passed isn't due */
#define RING_MS       60000
#define REPEATS       3 /* unanswered, before it is given up */
#define CHECK_MS      600000 /* the clock may be set meanwhile */
#define VERSION       1

struct alarm_file {
	uint32_t version;
	struct fw89_alarm_options options;
	uint32_t count;
	struct fw89_alarm alarms[FW89_ALARMS];
	uint32_t check;
};

static struct alarm_file f = {
        .version = VERSION, .options = {.level = 12, .snooze = 10, .vibrate = true, .rising = true}};
static bool loaded;
static int load_err;
static int64_t checked = -1; /* the alarms up to this minute have rung */
static struct {
	bool ringing;
	bool snoozed;
	uint8_t repeats;
	uint32_t at; /* the ringing's end, or the snooze's */
	char label[FW89_ALARM_LABEL];
	char time[16]; /* when it was due */
} now;

static uint32_t check_of(const struct alarm_file *d) {
	uint32_t v = 2166136261u;
	const uint8_t *p = (const uint8_t *)d;
	for (size_t i = 0; i < offsetof(struct alarm_file, check); i++)
		v = (v ^ p[i]) * 16777619u;
	return v;
}

static bool options_ok(const struct fw89_alarm_options *o) {
	return o->level && o->level <= FW89_VOLUME_MAX && o->snooze && o->snooze <= 60;
}

static bool alarms_ok(const struct fw89_alarm *a, unsigned n) {
	if (n > FW89_ALARMS)
		return false;
	for (unsigned i = 0; i < n; i++)
		if (a[i].minute >= ALARM_DAY || a[i].days > 0x7F || !memchr(a[i].label, 0, sizeof(a[i].label)))
			return false;
	return true;
}

static bool read_file(int fd, struct alarm_file *d) {
	char extra;
	bool ok = read(fd, d, sizeof(*d)) == sizeof(*d) && read(fd, &extra, 1) == 0;
	close(fd);
	return ok && d->version == VERSION && d->check == check_of(d) && options_ok(&d->options) &&
	       alarms_ok(d->alarms, d->count);
}

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct alarm_file d;
	int fd = open(path, O_RDONLY);
	return fd >= 0 && read_file(fd, &d);
}

static int load(void) {
	char path[128];
	if (UI_SHELL_ONLY)
		return -ENOSYS;
	if (loaded)
		return load_err;
	if (ui_power.starting)
		return -EAGAIN;
	loaded = true;
	load_err = fw89_fs_app_path("alarm", "list", path, sizeof(path));
	if (load_err)
		return load_err;
	struct alarm_file d;
	int fd = fw89_fs_open(path, complete, NULL);
	if (fd == -ENOENT)
		return 0;
	if (fd < 0)
		return load_err = fd;
	if (read_file(fd, &d)) {
		f = d;
	} else {
		char bad[128];
		fw89_fs_app_path("alarm", "list.bad", bad, sizeof(bad));
		unlink(bad);
		rename(path, bad);
		printf("ui: the alarms were damaged, kept as %s\n", bad);
	}
	return 0;
}

static int save(struct alarm_file *d) {
	char path[128];
	int err = load_err ? load_err : fw89_fs_app_path("alarm", "list", path, sizeof(path));
	d->check = check_of(d);
	return err ? err : fw89_fs_replace(path, d, sizeof(*d));
}

/* Days since 1970-01-01, after Howard Hinnant's days_from_civil (public domain). */
static int64_t days_of(int y, int m, int d) {
	y -= m <= 2;
	int era = y / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (unsigned)((153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1);
	return (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int64_t minute_now(void) {
	int h, m, wd, md, mo, y;
	ui_now(&h, &m, &wd, &md, &mo, &y);
	return days_of(y, mo + 1, md) * ALARM_DAY + h * 60 + m;
}

unsigned fw89_alarms_get(struct fw89_alarm *out) {
	load();
	memcpy(out, f.alarms, f.count * sizeof(*out));
	return f.count;
}

int fw89_alarms_set(const struct fw89_alarm *alarms, unsigned count) {
	int err = load();
	if (err)
		return err;
	if (!alarms_ok(alarms, count))
		return -EINVAL;
	struct alarm_file d = f;
	memset(d.alarms, 0, sizeof(d.alarms));
	for (unsigned i = 0; i < count; i++) {
		d.alarms[i].minute = alarms[i].minute;
		d.alarms[i].days = alarms[i].days;
		d.alarms[i].on = alarms[i].on;
		strcpy(d.alarms[i].label, alarms[i].label);
	}
	d.count = count;
	err = save(&d);
	if (err)
		return err;
	f = d;
	checked = minute_now();
	ui_status_changed();
	return 0;
}

void fw89_alarm_options_get(struct fw89_alarm_options *out) {
	load();
	*out = f.options;
}

int fw89_alarm_options_set(const struct fw89_alarm_options *options) {
	int err = load();
	if (err)
		return err;
	if (!options_ok(options))
		return -EINVAL;
	struct alarm_file d = f;
	d.options = *options;
	err = save(&d);
	if (!err)
		f = d;
	return err;
}

bool ui_alarm_set(void) {
	load();
	for (unsigned i = 0; i < f.count; i++)
		if (f.alarms[i].on)
			return true;
	return now.snoozed;
}

long fw89_alarm_next(void) {
	load();
	int64_t at = minute_now(), first = alarm_first(f.alarms, f.count, at);
	long next = first < 0 ? -1 : (long)(first - at);
	if (now.snoozed) {
		int32_t left = (int32_t)(now.at - ui_ms());
		long snooze = left > 0 ? (left + 59999) / 60000 : 0;
		if (next < 0 || snooze < next)
			next = snooze;
	}
	return next;
}

/* --- The one that rings --------------------------------------------------------------------- */

const char *ui_alarm_label(void) {
	return now.label[0] ? now.label : ui_tr("alarm.name");
}

static void silence(void) {
	now.ringing = false;
	ui_ring_alarm(false);
	if (ui_sysmodal_get() == UI_SYS_ALARM)
		ui_sysmodal_close();
}

static void snooze(void) {
	now.snoozed = true;
	now.at = ui_ms() + f.options.snooze * 60000u;
	silence();
	ui_status_changed();
}

static void ring(void) {
	now.snoozed = false;
	if (ui_call_shown) {
		ui_ring_waiting();
		ui_toast_show(ui_alarm_label(), FW89_ICON_ALARM);
		snooze();
		return;
	}
	now.ringing = true;
	now.at = ui_ms() + RING_MS;
	ui_sysmodal_show(UI_SYS_ALARM, 0);
	ui_ring_alarm(true);
}

void ui_alarm_interrupted(void) {
	if (now.ringing)
		snooze();
}

void ui_alarm_key(const struct fw89_key *k) {
	if (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_END) {
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_LONG) {
			silence();
			ui_status_changed();
		}
	} else if (k->type == FW89_KEY_PRESS &&
	           (k->role == FW89_ROLE_SOFT_LEFT || k->role == FW89_ROLE_CENTER ||
	                   k->role == FW89_ROLE_VOLUME_UP || k->role == FW89_ROLE_VOLUME_DOWN)) {
		char text[80];
		now.repeats = REPEATS;
		snooze();
		fw89_trn("alarm.snoozed", f.options.snooze, text, sizeof(text));
		ui_toast_show(text, FW89_ICON_ALARM);
	}
}

/* Takes what is due and turns the ones that ring once off. */
static bool take(int64_t at) {
	struct alarm_file d = f;
	bool due = false, once = false;
	for (unsigned i = 0; i < d.count; i++) {
		struct fw89_alarm *a = &d.alarms[i];
		int64_t t = alarm_due(a, checked);
		if (t < 0 || t > at)
			continue;
		if (!due)
			strcpy(now.label, a->label);
		due = true;
		if (!a->days) {
			a->on = false;
			once = true;
		}
	}
	checked = at;
	if (due)
		ui_clock_text(now.time, sizeof(now.time));
	if (once) {
		int err = save(&d);
		if (err)
			printf("ui: the alarms aren't saved: %d\n", err);
		f = d;
	}
	return due;
}

uint32_t ui_alarm_tick(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	if (load() == -EAGAIN)
		return UI_TICK_NONE; /* the end of the start draws */
	if (now.ringing) {
		uint32_t left = ui_tick_until(now.at);
		if (m != UI_SYS_ALARM) {
			snooze(); /* a screen that comes first */
		} else if (!left) {
			if (now.repeats) {
				now.repeats--;
				snooze();
			} else {
				silence();
				char text[80];
				snprintf(text, sizeof(text), "%s%s%s", now.time, now.label[0] ? "  " : "", now.label);
				ui_notice_show(ui_tr("alarm.missed"), text);
			}
		} else {
			return left;
		}
	}
	int64_t at = minute_now();
	if (checked < 0 || at > checked + LATE_MIN || at < checked - LATE_MIN)
		checked = at - (checked >= 0);
	if (m == UI_SYS_SHUTDOWN || m == UI_SYS_CHARGING || m == UI_SYS_BATTERY_EMPTY || m == UI_SYS_BOOT)
		return CHECK_MS;
	if (at > checked && take(at)) {
		now.repeats = REPEATS;
		ring();
		return 0;
	}
	uint32_t next = UI_TICK_NONE;
	if (now.snoozed) {
		int32_t left = (int32_t)(now.at - ui_ms());
		if (left <= 0) {
			ring();
			return 0;
		}
		next = (uint32_t)left;
	}
	int64_t first = alarm_first(f.alarms, f.count, checked);
	uint32_t minute = ui_next_minute_ms();
	if (first >= 0 && minute != UI_TICK_NONE)
		next = ui_tick_min(next, first - at > 10 ? CHECK_MS :
		                                 minute + (uint32_t)(first > at ? first - at - 1 : 0) * 60000u);
	return next;
}
