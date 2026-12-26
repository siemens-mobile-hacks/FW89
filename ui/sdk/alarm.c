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
#define VERSION       2

struct alarm_file {
	uint32_t version;
	struct fw89_alarm_options options;
	uint32_t count;
	struct fw89_alarm alarms[FW89_ALARMS];
	/* The minute (minute_now()) of the last alarm stopped in the minute it was due: after a restart
	   in that minute it doesn't ring again. Version 1 ends without it. */
	uint32_t stopped;
	uint32_t check;
};

static struct alarm_file f = {
        .version = VERSION, .options = {.level = 12, .snooze = 10, .vibrate = true, .rising = true}};
static bool loaded;
static int load_err;
static int64_t checked = -1; /* the alarms up to this minute have rung */
/* The alarms that were due and not stopped yet. Those that are due together ring as one. */
static struct pending {
	struct fw89_alarm of; /* minute ALARM_DAY: an app's (fw89_alarm_ring), not in the list */
	bool ringing; /* else it waits: snoozed, or another one rings */
	uint8_t repeats;
	uint32_t at;   /* when it rings again */
	int64_t due;
	char time[16]; /* when it was due */
} pending[FW89_ALARMS];
static unsigned pending_n;
static bool ringing;
static uint32_t ring_end;

static uint32_t check_of(const struct alarm_file *d, size_t len) {
	uint32_t v = 2166136261u;
	const uint8_t *p = (const uint8_t *)d;
	for (size_t i = 0; i < len; i++)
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
	const size_t v1 = offsetof(struct alarm_file, stopped);
	char extra;
	ssize_t n = read(fd, d, sizeof(*d));
	bool ok = n == sizeof(*d) && read(fd, &extra, 1) == 0 && d->version == VERSION &&
	          d->check == check_of(d, offsetof(struct alarm_file, check));
	close(fd);
	if (n == (ssize_t)(v1 + sizeof(d->check)) && d->version == 1 && d->stopped == check_of(d, v1)) {
		d->version = VERSION;
		d->stopped = 0;
		ok = true;
	}
	return ok && options_ok(&d->options) && alarms_ok(d->alarms, d->count);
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
		if (rename(path, bad) == 0)
			printf("ui: the alarms were damaged, kept as %s\n", bad);
		else
			printf("ui: the alarms were damaged and can't be set aside: %d\n", -errno);
	}
	return 0;
}

static int save(struct alarm_file *d) {
	char path[128];
	int err = load_err ? load_err : fw89_fs_app_path("alarm", "list", path, sizeof(path));
	d->check = check_of(d, offsetof(struct alarm_file, check));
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

static void silence(void);

static void forget(unsigned i) {
	memmove(&pending[i], &pending[i + 1], (--pending_n - i) * sizeof(pending[0]));
}

static bool same(const struct fw89_alarm *a, const struct fw89_alarm *b) {
	return a->minute == b->minute && a->days == b->days && !strcmp(a->label, b->label);
}

/* An alarm that was changed, switched off or deleted takes its snooze along. */
static void match_pending(void) {
	bool rings = false;
	for (unsigned i = 0; i < pending_n;) {
		struct pending *p = &pending[i];
		unsigned j = 0;
		if (p->of.minute == ALARM_DAY) {
			rings |= p->ringing;
			i++;
			continue;
		}
		while (j < f.count && (!same(&f.alarms[j], &p->of) || (p->of.on && !f.alarms[j].on)))
			j++;
		if (j == f.count) {
			forget(i);
			continue;
		}
		p->of.on = f.alarms[j].on;
		rings |= p->ringing;
		i++;
	}
	if (ringing && !rings)
		silence();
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
	match_pending();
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
	for (unsigned i = 0; i < pending_n; i++)
		if (!pending[i].ringing)
			return true;
	return false;
}

long fw89_alarm_next(void) {
	load();
	int64_t at = minute_now(), first = alarm_first(f.alarms, f.count, at);
	long next = first < 0 ? -1 : (long)(first - at);
	for (unsigned i = 0; i < pending_n; i++) {
		int32_t left = (int32_t)(pending[i].at - ui_ms());
		long snooze = left > 0 ? (left + 59999) / 60000 : 0;
		if (next < 0 || snooze < next)
			next = snooze;
	}
	return next;
}

/* --- The one that rings --------------------------------------------------------------------- */

const char *ui_alarm_label(void) {
	static char text[2 * FW89_ALARM_LABEL];
	size_t n = 0;
	text[0] = '\0';
	for (unsigned i = 0; i < pending_n && n < sizeof(text); i++)
		if (pending[i].ringing && pending[i].of.label[0])
			n += (size_t)snprintf(
			        text + n, sizeof(text) - n, "%s%s", n ? ", " : "", pending[i].of.label);
	return text[0] ? text : ui_tr("alarm.name");
}

static void silence(void) {
	ringing = false;
	ui_ring_alarm(false);
	if (ui_sysmodal_get() == UI_SYS_ALARM)
		ui_sysmodal_close();
}

static void snooze_one(struct pending *p) {
	p->ringing = false;
	p->at = ui_ms() + f.options.snooze * 60000u;
}

static void snooze(void) {
	for (unsigned i = 0; i < pending_n; i++)
		if (pending[i].ringing)
			snooze_one(&pending[i]);
	silence();
	ui_status_changed();
}

static void save_state(struct alarm_file *d) {
	int err = save(d);
	if (err)
		printf("ui: the alarms aren't saved: %d\n", err);
	f = *d;
}

static void stop(void) {
	int64_t now = minute_now();
	bool again = false; /* it would ring after a restart */
	for (unsigned i = pending_n; i--;)
		if (pending[i].ringing) {
			again |= pending[i].of.days && pending[i].due == now;
			forget(i);
		}
	silence();
	if (again) {
		struct alarm_file d = f;
		d.stopped = (uint32_t)now;
		save_state(&d);
	}
	ui_status_changed();
}

/* Nobody answered for a minute. */
static void unanswered(void) {
	silence();
	for (unsigned i = 0; i < pending_n;) {
		struct pending *p = &pending[i];
		if (p->ringing && !p->repeats) {
			char text[80];
			snprintf(text, sizeof(text), "%s%s%s", p->time, p->of.label[0] ? "  " : "", p->of.label);
			forget(i);
			ui_notice_show(ui_tr("alarm.missed"), text);
			continue;
		}
		if (p->ringing) {
			p->repeats--;
			snooze_one(p);
		}
		i++;
	}
	ui_status_changed();
}

/* The screen of a call that ended stays until the user closes it. */
static bool in_call(void) {
	return ui_call_shown && ui_call.st.state != FW89_CALL_ENDED;
}

/* Not ui_tick_until(): the test's hold stops what closes by itself, not the alarms. */
static uint32_t wait_ms(const struct pending *p) {
	int32_t left = (int32_t)(p->at - ui_ms());
	return left > 0 ? (uint32_t)left : 0;
}

static bool ring(void) {
	bool any = false;
	for (unsigned i = 0; i < pending_n; i++)
		if (!wait_ms(&pending[i]))
			any = pending[i].ringing = true;
	if (!any)
		return false;
	if (in_call()) {
		ui_ring_alarm_in_call();
		ui_toast_show(ui_alarm_label(), FW89_ICON_ALARM);
		snooze();
		return true;
	}
	ringing = true;
	ring_end = ui_ms() + RING_MS;
	ui_sysmodal_show(UI_SYS_ALARM, 0);
	ui_ring_alarm(true);
	return true;
}

void ui_alarm_interrupted(void) {
	if (ringing)
		snooze();
}

void ui_alarm_key(const struct fw89_key *k) {
	if (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_END) {
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_LONG)
			stop();
	} else if (k->type == FW89_KEY_PRESS &&
	           (k->role == FW89_ROLE_SOFT_LEFT || k->role == FW89_ROLE_CENTER ||
	                   k->role == FW89_ROLE_VOLUME_UP || k->role == FW89_ROLE_VOLUME_DOWN)) {
		char text[80];
		for (unsigned i = 0; i < pending_n; i++)
			if (pending[i].ringing)
				pending[i].repeats = REPEATS;
		snooze();
		fw89_trn("alarm.snoozed", f.options.snooze, text, sizeof(text));
		ui_toast_show(text, FW89_ICON_ALARM);
	}
}

static int add_pending(const struct fw89_alarm *a, uint8_t repeats, int64_t due) {
	unsigned i = 0;
	while (i < pending_n && !same(&pending[i].of, a))
		i++;
	if (i == FW89_ALARMS)
		return -EBUSY;
	if (i == pending_n)
		pending[pending_n++].ringing = false;
	pending[i].of = *a;
	pending[i].repeats = repeats;
	pending[i].at = ui_ms();
	pending[i].due = due;
	ui_clock_text(pending[i].time, sizeof(pending[i].time));
	return 0;
}

int fw89_alarm_ring(const char *label) {
	struct fw89_alarm a = {.minute = ALARM_DAY, .on = true};
	size_t n = strlen(label);
	if (!n || n >= sizeof(a.label))
		return -EINVAL;
	if (UI_SHELL_ONLY)
		return -ENOSYS;
	if (ui_power.starting)
		return -EAGAIN;
	strcpy(a.label, label);
	int err = add_pending(&a, 0, -1);
	ui_status_changed();
	return err;
}

/* Takes what is due and turns the ones that ring once off. */
static void take(int64_t at) {
	struct alarm_file d = f;
	bool once = false;
	for (unsigned i = 0; i < d.count; i++) {
		struct fw89_alarm *a = &d.alarms[i];
		int64_t t = alarm_due(a, checked);
		if (t < 0 || t > at)
			continue;
		if (!a->days) {
			a->on = false;
			once = true;
		}
		add_pending(a, REPEATS, t);
	}
	checked = at;
	if (once) {
		save_state(&d);
		/* The Alarm app's list under the dialog. */
		fw89_screen *s = ui_front();
		if (s->app && !strcmp(s->app->def->id, "alarm") && !strcmp(s->def->id, "alarm"))
			fw89_screen_rebuild(s);
	}
}

uint32_t ui_alarm_tick(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	if (load() == -EAGAIN)
		return UI_TICK_NONE; /* the end of the start draws */
	bool off = m == UI_SYS_SHUTDOWN || m == UI_SYS_CHARGING || m == UI_SYS_BATTERY_EMPTY ||
	           m == UI_SYS_BOOT;
	int64_t at = minute_now();
	/* At the start too: the minute the phone was restarted in is not lost. */
	if (checked < 0)
		checked = at == f.stopped ? at : at - 1;
	else if (at > checked + LATE_MIN || at < checked - LATE_MIN)
		checked = at - 1;
	if (!off && at > checked)
		take(at);
	uint32_t minute = ui_next_minute_ms();
	if (ringing) {
		uint32_t left = ui_tick_until(ring_end);
		if (m != UI_SYS_ALARM || in_call())
			snooze(); /* what comes first */
		else if (!left)
			unanswered();
		else
			return ui_tick_min(left, minute);
	}
	if (off)
		return CHECK_MS;
	if (ring())
		return 0;
	uint32_t next = UI_TICK_NONE;
	for (unsigned i = 0; i < pending_n; i++)
		next = ui_tick_min(next, wait_ms(&pending[i]));
	int64_t first = alarm_first(f.alarms, f.count, checked);
	if (first >= 0 && minute != UI_TICK_NONE)
		next = ui_tick_min(next, first - at > 10 ? CHECK_MS :
		                                 minute + (uint32_t)(first > at ? first - at - 1 : 0) * 60000u);
	return next;
}
