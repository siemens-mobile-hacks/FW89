/* SPDX-License-Identifier: MIT */
/*
 * The alarms (fw89/alarm.h; doc/ui/README.md, "Alarm"): their file, when they are due, the one that
 * rings, and the RTC's alarm, which starts the phone for the next one. A phone that this alarm or
 * the charger started is in a reduced mode (ui_power.alarm_mode, charge_mode): it only rings.
 * The reminders (reminder.c) have the same clock, RTC alarm and dialog, and come after the alarms.
 */
#include <fw89/system/app.h>
#include <fw89/system/fs.h>
#include <fw89/system/alarm.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <fw89/alarm.h>
#include <fw89/timer.h>
#include <fw89/audio.h>
#include <fw89/fs.h>
#include <fw89/ui.h>

#include "alarm_time.h"
#include "clock.h"
#include "reminder.h"
#include "stock_clock.h"
#include "ui/core.h"
#include "ui/missed.h"
#include "ui/port.h"
#include "ui/sounds.h"

#define LATE_MIN 10 /* the clock moved by more: it was set, and what it passed isn't due */
#define RING_MS  60000
#define ASK_MS   60000  /* "Switch on the phone?" */
#define CHECK_MS 600000 /* the clock may be set meanwhile */
#define VERSION  4
#define BACK_MIN (3 * ALARM_DAY) /* how old a missed one is told at most: a weekend without power \
	                              */
#define TOLD_MAGIC 0x31444c54u   /* "TLD1" */

struct saved_alarm {
	struct alarm_entry of;
	uint8_t repeats;
	uint32_t at;  /* when it rings again, in seconds UTC */
	uint32_t due; /* when it first did, in minutes UTC */
};

struct alarm_file {
	uint32_t version;
	struct alarm_policy options;
	uint32_t count;
	struct alarm_entry alarms[FW89_ALARM_MAX_COUNT];
	/* The alarms up to this minute (UTC) were answered: they don't ring again after a restart in
	   that minute. Version 1 ends before it, version 2 after it, with a local time in it. */
	uint32_t taken;
	uint32_t auto_snooze; /* 0 or 1: an unanswered alarm returns */
	/* What waits, for a phone that goes off meanwhile: snoozed, or due and not answered yet. */
	uint32_t waiting;
	struct saved_alarm wait[FW89_ALARM_MAX_COUNT];
	struct saved_alarm missed; /* of an older firmware: to be told; at 0: none */
	uint32_t last_id;
	uint32_t ids[FW89_ALARM_MAX_COUNT], wait_ids[FW89_ALARM_MAX_COUNT];
	uint32_t check;
};

static struct alarm_file f = {
        .version = VERSION, .options = {.level = 12, .snooze = 9, .vibrate = true, .rising = true}};
static bool loaded;
static int load_err;
static int64_t checked = -1; /* the alarms up to this minute (UTC) have rung */
static int64_t ring_after = -1; /* of what is taken next, those up to this minute are only told as missed */
/* The file "told": what was due up to this minute rang, showed or was told; 0: not known. Looked at
   again when told_new: then something may lie between it and `checked`. */
static int64_t told;
static bool told_new;
static int64_t behind;       /* `told` when the phone started with an older clock; 0: it didn't */
static int64_t armed = -2;   /* the RTC's alarm, in seconds UTC; -1 none, -2 not known yet */
static int64_t moved_s;      /* the clock's moves so far (ui_clock_now) */
static bool resave;          /* the file has what is missed.c's now */
static bool over;            /* a reduced mode was told that nothing rings any more */
static uint32_t ask_end;
/* The alarms that were due and not stopped yet. Those that are due together ring as one. */
static struct pending {
	uint32_t id;
	struct alarm_entry of; /* minute ALARM_DAY: an app's (fw89_alarm_ring_now), not in the list */
	bool ringing; /* else it waits: snoozed, or another one rings */
	uint8_t repeats;
	uint32_t at; /* when it rings again, on ui_ms() */
	int64_t utc; /* the same in seconds UTC, for the RTC and the file */
	int64_t due; /* when it first was, in minutes UTC */
} pending[FW89_ALARM_MAX_COUNT];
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

static bool options_ok(const struct alarm_policy *o) {
	return o->level && o->level <= FW89_VOLUME_MAX && o->snooze && o->snooze <= 60;
}

static bool alarms_ok(const struct alarm_entry *a, unsigned n) {
	if (n > FW89_ALARM_MAX_COUNT)
		return false;
	for (unsigned i = 0; i < n; i++)
		if (a[i].minute >= ALARM_DAY || a[i].days > 0x7F || !memchr(a[i].label, 0, sizeof(a[i].label)))
			return false;
	return true;
}

static bool read_file(int fd, struct alarm_file *d) {
	const size_t old = offsetof(struct alarm_file, taken);
	/* The checksum follows what the version has. */
	const size_t sizes[VERSION] = {old, old + sizeof(d->taken),
	        offsetof(struct alarm_file, last_id), offsetof(struct alarm_file, check)};
	uint32_t check;
	char extra;
	ssize_t n = read(fd, d, sizeof(*d));
	bool whole = n >= (ssize_t)sizeof(d->version) && read(fd, &extra, 1) == 0;
	close(fd);
	if (!whole || !d->version || d->version > VERSION)
		return false;
	size_t len = sizes[d->version - 1];
	if (n != (ssize_t)(len + sizeof(check)))
		return false;
	memcpy(&check, (char *)d + len, sizeof(check));
	if (check != check_of(d, len))
		return false;
	if (d->version < 3)
		memset((char *)d + old, 0, sizeof(*d) - old);
	if (d->version < VERSION) {
		if (d->count > FW89_ALARM_MAX_COUNT || d->waiting > FW89_ALARM_MAX_COUNT)
			return false;
		memset(&d->last_id, 0, sizeof(*d) - offsetof(struct alarm_file, last_id));
		for (unsigned i = 0; i < d->count; i++) {
			d->ids[i] = ++d->last_id;
			for (unsigned j = 0; j < d->waiting; j++)
				if (!memcmp(&d->alarms[i], &d->wait[j].of, sizeof(d->alarms[i])))
					d->wait_ids[j] = d->ids[i];
		}
	}
	d->version = VERSION;
	if (!options_ok(&d->options) || !alarms_ok(d->alarms, d->count) || d->waiting > FW89_ALARM_MAX_COUNT)
		return false;
	for (unsigned i = 0; i < d->count; i++) {
		if (!d->ids[i] || d->ids[i] > d->last_id)
			return false;
		for (unsigned j = 0; j < i; j++)
			if (d->ids[j] == d->ids[i])
				return false;
	}
	for (unsigned i = 0; i < d->waiting; i++)
		if (!memchr(d->wait[i].of.label, 0, FW89_ALARM_LABEL_SIZE))
			return false;
	return memchr(d->missed.of.label, 0, FW89_ALARM_LABEL_SIZE) != NULL;
}

static bool reduced(void) {
	return ui_power.alarm_mode || ui_power.charge_mode;
}

static int64_t utc_now(void);
static int64_t minute_now(void);

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct alarm_file d;
	int fd = open(path, O_RDONLY);
	return fd >= 0 && read_file(fd, &d);
}

static int save(struct alarm_file *d);

/* FW89 has no alarms yet: the stock's is the first. */
static void take_stock(void) {
	struct stock_alarm s;
	if (!stock_alarm_read(STOCK_ALARM_FILE, &s))
		return;
	f.alarms[0] = s.alarm;
	f.ids[0] = ++f.last_id;
	f.count = 1;
	f.auto_snooze = s.auto_snooze;
	if (s.snooze)
		f.options.snooze = (uint8_t)s.snooze;
	struct alarm_file d = f;
	int err = save(&d);
	printf("ui: the stock's alarm taken over: %d\n", err);
}

static void missed(const struct alarm_entry *of, int64_t due);

static int load(void) {
	char path[128];
	if (UI_SHELL_ONLY)
		return -ENOSYS;
	if (loaded)
		return load_err;
	if (ui_power.starting && !reduced())
		return -EAGAIN;
	loaded = true;
	load_err = fw89_app_get_file_path("alarm", "list", path, sizeof(path));
	if (load_err)
		return load_err;
	struct alarm_file d;
	int fd = fw89_file_open_legacy(path, complete, NULL);
	if (fd == -ENOENT) {
		take_stock();
		return 0;
	}
	if (fd < 0)
		return load_err = fd;
	if (read_file(fd, &d)) {
		f = d;
		int64_t now = utc_now();
		for (unsigned i = 0; i < d.waiting; i++) {
			const struct saved_alarm *w = &d.wait[i];
			int64_t left = w->at - now;
			if (left < -LATE_MIN * 60) {
				missed(&w->of, w->due); /* the phone was off, or its battery out */
				resave = true;
				continue;
			}
			pending[pending_n++] = (struct pending){.id = d.wait_ids[i], .of = w->of,
			        .repeats = w->repeats,
			        .at = ui_ms() + (left > 0 ? (uint32_t)left * 1000u : 0),
			        .utc = w->at,
			        .due = w->due};
		}
		if (d.missed.at) {
			missed(&d.missed.of, d.missed.due);
			memset(&f.missed, 0, sizeof(f.missed));
			resave = true;
		}
		ui_missed_save();
	} else {
		char bad[128];
		fw89_app_get_file_path("alarm", "list.bad", bad, sizeof(bad));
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
	int err = load_err ? load_err : fw89_app_get_file_path("alarm", "list", path, sizeof(path));
	d->check = check_of(d, offsetof(struct alarm_file, check));
	if (!err)
		err = fw89_file_replace(path, d, sizeof(*d));
	if (!err)
		ui_sdk_notify(FW89_EVENT_SCHEDULE);
	return err;
}

/* Days since 1970-01-01, after Howard Hinnant's days_from_civil (public domain). */
static int64_t days_of(int y, int m, int d) {
	y -= m <= 2;
	int era = y / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (unsigned)((153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1);
	return (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static bool test_clock(void) {
	return ui_test.clock_min >= 0 || ui_test.year;
}

static int64_t utc_now(void) {
	if (!test_clock())
		return time(NULL);
	int h, m, wd, md, mo, y;
	ui_now(&h, &m, &wd, &md, &mo, &y);
	return alarm_utc(days_of(y, mo + 1, md) * ALARM_DAY + h * 60 + m, ui_zone_offset) * 60;
}

static int64_t minute_now(void) {
	return utc_now() / 60;
}

int fw89_alarm_list(struct fw89_alarm *out, unsigned capacity) {
	if (!out && capacity)
		return -EINVAL;
	int err = load();
	if (err)
		return err;
	for (unsigned i = 0; i < capacity && i < f.count; i++) {
		const struct alarm_entry *a = &f.alarms[i];
		out[i] = (struct fw89_alarm){.id = f.ids[i], .minute_of_day = a->minute,
		        .days = a->days, .enabled = a->on};
		strcpy(out[i].label, a->label);
	}
	return (int)f.count;
}

static void silence(void);

static void forget(unsigned i) {
	memmove(&pending[i], &pending[i + 1], (--pending_n - i) * sizeof(pending[0]));
}

static bool same(const struct alarm_entry *a, const struct alarm_entry *b) {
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
		while (j < f.count && (f.ids[j] != p->id || !same(&f.alarms[j], &p->of) || (p->of.on && !f.alarms[j].on)))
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

static void save_state(struct alarm_file *d) {
	int err = save(d);
	if (err)
		printf("ui: the alarms aren't saved: %d\n", err);
	f = *d;
}

/* What waits, into the file if it isn't there so; always: also when only `taken` is new. */
static void save_pending(bool always) {
	struct alarm_file d = f;
	memset(d.wait, 0, sizeof(d.wait));
	d.waiting = pending_n;
	for (unsigned i = 0; i < pending_n; i++) {
		const struct pending *p = &pending[i];
		d.wait_ids[i] = p->id;
		d.wait[i].of = p->of;
		d.wait[i].repeats = p->repeats;
		d.wait[i].at = (uint32_t)p->utc;
		d.wait[i].due = (uint32_t)p->due;
	}
	if (always || d.waiting != f.waiting || memcmp(d.wait, f.wait, sizeof(d.wait))) {
		if (checked >= 0)
			d.taken = (uint32_t)checked;
		save_state(&d);
	}
}

/* Drop canceled snoozes in the same atomic write as the change to the list. */
static int publish(struct alarm_file *d, uint32_t changed) {
	for (unsigned i = 0; i < d->waiting;) {
		if (!changed || d->wait_ids[i] != changed) {
			i++;
			continue;
		}
		d->waiting--;
		d->wait[i] = d->wait[d->waiting];
		d->wait_ids[i] = d->wait_ids[d->waiting];
	}
	/* Writing can take seconds on a busy disk: what falls due meanwhile still rings. */
	int64_t from = minute_now();
	int err = save(d);
	if (err)
		return err;
	f = *d;
	checked = from;
	told_new = true;
	match_pending();
	if (f.waiting)
		save_pending(false);
	ui_status_changed();
	return 0;
}

int fw89_alarm_save(struct fw89_alarm *alarm) {
	if (!alarm || alarm->minute_of_day >= ALARM_DAY || alarm->days > 0x7f ||
	        !memchr(alarm->label, 0, sizeof(alarm->label)))
		return -EINVAL;
	int err = load();
	if (err)
		return err;
	struct alarm_file d = f;
	unsigned i = 0;
	while (i < d.count && d.ids[i] != alarm->id)
		i++;
	if (i == d.count) {
		if (alarm->id)
			return -ENOENT;
		if (i == FW89_ALARM_MAX_COUNT)
			return -ENOSPC;
		if (d.last_id == UINT32_MAX)
			return -EOVERFLOW;
		d.ids[i] = ++d.last_id;
		d.count++;
	}
	struct alarm_entry entry = {.minute = alarm->minute_of_day, .days = alarm->days,
	        .on = alarm->enabled};
	strcpy(entry.label, alarm->label);
	bool changed = !same(&d.alarms[i], &entry) || (!entry.on && d.alarms[i].on);
	d.alarms[i] = entry;
	err = publish(&d, changed ? d.ids[i] : 0);
	if (!err)
		alarm->id = d.ids[i];
	return err;
}

int fw89_alarm_delete(uint32_t id) {
	if (!id)
		return -EINVAL;
	int err = load();
	if (err)
		return err;
	struct alarm_file d = f;
	unsigned i = 0;
	while (i < d.count && d.ids[i] != id)
		i++;
	if (i == d.count)
		return -ENOENT;
	unsigned n = --d.count - i;
	memmove(d.alarms + i, d.alarms + i + 1, n * sizeof(d.alarms[0]));
	memmove(d.ids + i, d.ids + i + 1, n * sizeof(d.ids[0]));
	memset(d.alarms + d.count, 0, sizeof(d.alarms[0]));
	d.ids[d.count] = 0;
	return publish(&d, id);
}

void fw89_alarm_get_options(struct fw89_alarm_options *out) {
	load();
	if (out)
		*out = (struct fw89_alarm_options){.volume = f.options.level,
		        .snooze_minutes = f.options.snooze, .auto_snooze = f.auto_snooze,
		        .vibrate = f.options.vibrate, .rising_volume = f.options.rising};
}

int fw89_alarm_set_options(const struct fw89_alarm_options *options) {
	if (!options)
		return -EINVAL;
	int err = load();
	if (err)
		return err;
	struct alarm_file d = f;
	d.options = (struct alarm_policy){.level = options->volume, .snooze = options->snooze_minutes,
	        .rising = options->rising_volume, .vibrate = options->vibrate};
	if (!options_ok(&d.options))
		return -EINVAL;
	d.auto_snooze = options->auto_snooze;
	err = save(&d);
	if (!err)
		f = d;
	return err;
}

static struct pending *snoozed(uint32_t id) {
	load();
	for (unsigned i = 0; i < pending_n; i++)
		if (pending[i].id == id && pending[i].of.minute != ALARM_DAY && !pending[i].ringing)
			return &pending[i];
	return NULL;
}

uint32_t fw89_alarm_snoozed_until(uint32_t id) {
	const struct pending *p = snoozed(id);
	return p && p->utc > utc_now() ? (uint32_t)p->utc : 0;
}

int fw89_alarm_end_snooze(uint32_t id) {
	const struct pending *p = snoozed(id);
	if (!p)
		return -ENOENT;
	forget((unsigned)(p - pending));
	save_pending(false);
	ui_status_changed();
	return 0;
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

int fw89_alarm_get_next(struct fw89_next_alarm *out) {
	if (!out)
		return -EINVAL;
	load();
	if (load_err)
		return load_err;
	int64_t first = alarm_first(f.alarms, f.count, minute_now(), ui_zone_offset);
	int64_t at = first < 0 ? -1 : first * 60;
	for (unsigned i = 0; i < pending_n; i++)
		if (!pending[i].ringing && (at < 0 || pending[i].utc < at))
			at = pending[i].utc;
	if (at < 0)
		return -ENOENT;
	if (at > UINT32_MAX)
		return -EOVERFLOW;
	out->unix_time = (uint32_t)at;
	return 0;
}

/* --- The one that rings --------------------------------------------------------------------- */

const char *ui_alarm_label(void) {
	static char text[2 * FW89_ALARM_LABEL_SIZE];
	size_t n = 0;
	text[0] = '\0';
	for (unsigned i = 0; i < pending_n && n < sizeof(text); i++)
		if (pending[i].ringing && pending[i].of.label[0])
			n += (size_t)snprintf(
			        text + n, sizeof(text) - n, "%s%s", n ? ", " : "", pending[i].of.label);
	return text[0] ? text : ui_tr("alarm.name");
}

/* What a reduced mode shows while nothing rings. */
static void base_screen(void) {
	if (ui_power.charge_mode)
		ui_sysmodal_show(UI_SYS_CHARGING, 0);
	else if (ui_power.alarm_mode)
		ui_sysmodal_show(UI_SYS_BOOT, 0);
	else
		ui_sysmodal_close();
}

static void silence(void) {
	ringing = false;
	ui_ring_alarm(false);
	if (ui_sysmodal_get() == UI_SYS_ALARM)
		base_screen();
}

/* --- What was due while the phone had no power ----------------------------------------------- */

struct told_file {
	uint32_t magic, minute, check;
};

static bool read_told(int fd, struct told_file *t) {
	char extra;
	bool ok = read(fd, t, sizeof(*t)) == sizeof(*t) && read(fd, &extra, 1) == 0;
	close(fd);
	return ok && t->magic == TOLD_MAGIC && t->check == ~t->minute;
}

static bool told_complete(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);
	return fd >= 0 && read_told(fd, ctx);
}

static void told_load(void) {
	char path[128];
	struct told_file t;
	int fd = fw89_app_get_file_path("alarm", "told", path, sizeof(path))
	                 ? -1
	                 : fw89_file_open_legacy(path, told_complete, &t);
	told = fd >= 0 && read_told(fd, &t) ? t.minute : 0;
}

/* Written only when something was due, entered or passed since: not in every minute the phone is
 * on. */
static void told_sync(void) {
	char path[128];
	if (!told_new || ringing || checked < 0)
		return;
	told_new = false;
	if (told && told <= checked) {
		int64_t first = alarm_first(f.alarms, f.count, told, ui_zone_offset);
		int64_t reminder = ui_reminder_first(told);
		if (first < 0 || (reminder >= 0 && reminder < first))
			first = reminder;
		if (first < 0 || first > checked)
			return;
	}
	struct told_file t = {TOLD_MAGIC, (uint32_t)checked, ~(uint32_t)checked};
	int err = fw89_app_get_file_path("alarm", "told", path, sizeof(path));
	if (!err)
		err = fw89_file_replace(path, &t, sizeof(t));
	if (err)
		printf("ui: the alarms' last minute isn't saved: %d\n", err);
	told = checked;
}

/* From here on what is due: as `checked`, or further back when the phone wasn't there. */
static void look_from(int64_t last, int64_t at) {
	ring_after = checked;
	if (!last || last >= checked)
		return;
	checked = last > at - BACK_MIN ? last : at - BACK_MIN;
	told_new = true;
}

/* Nothing rings any more: a phone in a reduced mode goes off again, or on charging. */
static void arm(void);
static void reduced_over(void) {
	if (!reduced() || over)
		return;
	told_sync();
	enum ui_sysmodal m = ui_sysmodal_get();
	if (ui_reminder_waits()) {
		if (m == UI_SYS_ALARM_ASK)
			base_screen();
		return; /* its turn now */
	}
	over = true;
	if (m == UI_SYS_ALARM_ASK)
		base_screen();
	/* Now: the switch-off that follows leaves this thread no other tick. */
	arm();
	ui_power_alarm(false);
}

int64_t ui_alarm_now(void) {
	return utc_now();
}

bool ui_alarm_reduced(void) {
	return reduced();
}

void ui_alarm_show(void) {
	over = false;
	if (reduced())
		ui_power_alarm(true);
	ui_sysmodal_show(UI_SYS_ALARM, 0);
}

void ui_alarm_close(void) {
	ui_ring_alarm(false);
	if (ui_sysmodal_get() == UI_SYS_ALARM)
		base_screen();
	reduced_over();
}

static void snooze_one(struct pending *p) {
	p->ringing = false;
	p->at = ui_ms() + f.options.snooze * 60000u;
	p->utc = utc_now() + f.options.snooze * 60;
}

static void snooze(void) {
	ui_sdk_notify(FW89_EVENT_SCHEDULE);
	for (unsigned i = 0; i < pending_n; i++)
		if (pending[i].ringing)
			snooze_one(&pending[i]);
	silence();
	save_pending(false);
	ui_status_changed();
}

static void stop(void) {
	ui_sdk_notify(FW89_EVENT_SCHEDULE);
	int64_t now = minute_now();
	bool again = reduced(); /* it would ring after a restart */
	for (unsigned i = pending_n; i--;)
		if (pending[i].ringing) {
			again |= pending[i].of.days && pending[i].due == now;
			forget(i);
		}
	silence();
	save_pending(again);
	told_sync();
	ui_status_changed();
}

static void missed(const struct alarm_entry *of, int64_t due) {
	struct missed_item it = {.kind = MISSED_ALARM, .at = (uint32_t)(due * 60)};
	snprintf(it.text, sizeof(it.text), "%s", of->label);
	ui_missed_add(&it);
}

/* Nobody answered for a minute: it returns twice at most, and only when so set, as the stock's
   (doc/hw/alarm-stock.md fact 11). */
static void unanswered(void) {
	silence();
	for (unsigned i = 0; i < pending_n;) {
		struct pending *p = &pending[i];
		if (p->ringing && !p->repeats) {
			missed(&p->of, p->due);
			forget(i);
			continue;
		}
		if (p->ringing) {
			p->repeats--;
			snooze_one(p);
		}
		i++;
	}
	ui_missed_save();
	save_pending(reduced());
	ui_status_changed();
	reduced_over();
}

/* The screen of a call that ended stays until the user closes it. */
static bool in_call(void) {
	return ui_call_live();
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
	ui_reminder_hide(false);
	ui_alarm_show();
	ui_ring_alarm(true);
	return true;
}

void ui_alarm_interrupted(void) {
	if (ringing)
		snooze();
	else
		ui_reminder_hide(true);
}

static uint8_t repeats(void) {
	return f.auto_snooze ? 2 : 0;
}

static void switch_on(void) {
	ui_power_switch_on();
	ui_power_switched_on();
}

/* After "Stop" in a phone that the alarm or the charger started, as in the stock
   (doc/hw/alarm-stock.md facts 17, 19). */
static void ask(void) {
	ask_end = ui_ms() + ASK_MS;
	ui_sysmodal_show(UI_SYS_ALARM_ASK, 0);
}

static void ask_key(const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT || k->role == FW89_KEY_ROLE_CENTER)
		switch_on();
	else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)
		reduced_over();
}

static void snooze_key(void) {
	char text[80];
	for (unsigned i = 0; i < pending_n; i++)
		if (pending[i].ringing)
			pending[i].repeats = repeats();
	snooze();
	fw89_trn("alarm.snoozed", f.options.snooze, text, sizeof(text));
	ui_toast_show(text, FW89_ICON_ALARM);
	reduced_over();
}

void ui_alarm_key(const struct fw89_key *k) {
	static uint8_t held; /* a side or media key that was pressed while it rang */
	bool press = k->type == FW89_KEY_PRESS, longer = k->type == FW89_KEY_LONG_PRESS;
	if (ui_reminder_shown()) {
		ui_reminder_key(k);
		return;
	}
	if (ui_sysmodal_get() == UI_SYS_ALARM_ASK) {
		ask_key(k);
		return;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_END:
			if (press || longer) {
				stop();
				if (reduced())
					switch_on();
			}
			return;
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (press || longer) {
				stop();
				if (reduced())
					ask();
			}
			return;
		case FW89_KEY_ROLE_VOLUME_UP:
		case FW89_KEY_ROLE_VOLUME_DOWN:
		case FW89_KEY_ROLE_PLAY_PAUSE:
		case FW89_KEY_ROLE_MUSIC:
			/* Released soon it is snoozed, held it is stopped. */
			if (press) {
				held = k->code;
			} else if (longer && held == k->code) {
				held = 0;
				stop();
				if (reduced())
					ask();
			} else if (k->type == FW89_KEY_RELEASE && held == k->code) {
				held = 0;
				snooze_key();
			}
			return;
		default:
			if (press)
				snooze_key();
	}
}

static int add_pending(uint32_t id, const struct alarm_entry *a, uint8_t times, int64_t due) {
	unsigned i = 0;
	while (i < pending_n && (pending[i].id != id || !same(&pending[i].of, a)))
		i++;
	if (i == FW89_ALARM_MAX_COUNT)
		return -EBUSY;
	if (i == pending_n)
		pending[pending_n++].ringing = false;
	pending[i].id = id;
	pending[i].of = *a;
	pending[i].repeats = times;
	pending[i].at = ui_ms();
	pending[i].utc = utc_now();
	pending[i].due = due;
	return 0;
}

int fw89_alarm_ring_now(const char *label) {
	struct alarm_entry a = {.minute = ALARM_DAY, .on = true};
	size_t n = strlen(label);
	if (!n || n >= sizeof(a.label))
		return -EINVAL;
	if (UI_SHELL_ONLY)
		return -ENOSYS;
	if (ui_power.starting)
		return -EAGAIN;
	strcpy(a.label, label);
	int err = add_pending(0, &a, 0, minute_now());
	ui_status_changed();
	return err;
}

/* Takes what is due and turns the ones that ring once off. */
static void take(int64_t at) {
	struct alarm_file d = f;
	bool once = false;
	/* The list may have been saved after "told" was. */
	int64_t after = f.taken > checked && f.taken <= at ? f.taken : checked;
	for (unsigned i = 0; i < d.count; i++) {
		struct alarm_entry *a = &d.alarms[i];
		int64_t t = alarm_due(a, after, ui_zone_offset), later;
		if (t < 0 || t > at)
			continue;
		if (!a->days) {
			a->on = false;
			once = true;
		}
		/* The last of those that were missed. */
		while (a->days && (later = alarm_due(a, t, ui_zone_offset)) >= 0 && later <= at)
			t = later;
		if (t <= ring_after)
			missed(a, t);
		else
			add_pending(d.ids[i], a, repeats(), t);
		told_new = true;
	}
	told_new |= ui_reminder_take(checked, at, ring_after);
	ui_missed_save();
	checked = at;
	if (once) {
		f = d;
		save_pending(true);
		/* The Alarm app's list under the dialog. */
		fw89_screen *s = ui_front();
		if (s->app && !strcmp(s->app->def->id, "alarm") && !strcmp(s->def->id, "alarm"))
			fw89_screen_rebuild(s);
	}
}

/* The RTC starts the phone for what comes first, snoozed ones included. The next alarm is armed as
   soon as this one rings: whatever ends the session, the phone starts for it. */
static void arm(void) {
	int64_t first = alarm_first(f.alarms, f.count, checked, ui_zone_offset);
	int64_t next = first < 0 ? -1 : first * 60;
	for (unsigned i = 0; i < pending_n; i++)
		if (!pending[i].ringing && (next < 0 || pending[i].utc < next))
			next = pending[i].utc;
	const int64_t reminders[] = {ui_reminder_first(checked), ui_reminder_snoozed()};
	for (unsigned i = 0; i < 2; i++) {
		int64_t at = i || reminders[i] < 0 ? reminders[i] : reminders[i] * 60;
		if (at >= 0 && (next < 0 || at < next))
			next = at;
	}
	if (next == armed || test_clock())
		return;
	armed = next;
	ui_port_alarm(next);
}

void ui_alarm_told_new(void) {
	told_new = true;
}

/* The clock was set: what is snoozed keeps its distance. */
static void follow_clock(void) {
	int64_t moved;
	ui_clock_now(&moved);
	int64_t by = moved - moved_s;
	moved_s = moved;
	if (!by)
		return;
	ui_reminder_moved(by);
	if (!pending_n)
		return;
	for (unsigned i = 0; i < pending_n; i++)
		pending[i].utc += by;
	save_pending(false);
}

static uint32_t tick(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	if (load() == -EAGAIN)
		return UI_TICK_NONE; /* the end of the start draws */
	bool off = m == UI_SYS_SHUTDOWN || m == UI_SYS_BATTERY_EMPTY ||
	           (m == UI_SYS_BOOT && !ui_power.alarm_mode);
	int64_t at = minute_now();
	follow_clock();
	/* At the start too: the minute the phone was restarted in is not lost, nor, when the RTC's
	   alarm started it, that alarm's and the one before, in which it may have gone off. */
	if (checked < 0) {
		int64_t from = ui_port_alarm_started() / 60;
		checked = at - 1;
		if (from && from <= at && from + LATE_MIN >= at)
			checked = from - 2;
		if (f.taken > checked && f.taken <= at)
			checked = f.taken;
		told_load();
		if (told > at)
			behind = told;
		told_new = !told;
		look_from(told, at);
	} else if (at > checked + LATE_MIN || at < checked - LATE_MIN) {
		/* It was set over what is between, but for what the phone had no power for. */
		checked = at - 1;
		told_new = true;
		look_from(at > behind ? behind : 0, at);
		if (at > behind)
			behind = 0;
	}
	if (!off && at > checked)
		take(at);
	if (resave) {
		resave = false;
		save_pending(true);
	}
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
	if (m == UI_SYS_ALARM_ASK) {
		uint32_t left = ui_tick_until(ask_end);
		if (left)
			return ui_tick_min(left, minute);
		reduced_over();
	} else if (ui_power.alarm_mode && !ui_reminder_shown()) {
		reduced_over(); /* nothing was due */
	}
	uint32_t next = UI_TICK_NONE;
	for (unsigned i = 0; i < pending_n; i++)
		next = ui_tick_min(next, wait_ms(&pending[i]));
	int64_t first = alarm_first(f.alarms, f.count, checked, ui_zone_offset);
	int64_t reminder = ui_reminder_first(checked);
	if (reminder >= 0 && (first < 0 || reminder < first))
		first = reminder;
	if (first >= 0 && minute != UI_TICK_NONE)
		next = ui_tick_min(next, first - at > 10 ? CHECK_MS :
		                                 minute + (uint32_t)(first > at ? first - at - 1 : 0) * 60000u);
	return next;
}

static unsigned duration_s = 300;
static uint32_t left_ms = 300000, expires_ms;
static bool counting;

static uint32_t remaining_ms(void) {
	if (!counting)
		return left_ms;
	int32_t left = (int32_t)(expires_ms - fw89_uptime_ms());
	return left > 0 ? (uint32_t)left : 0;
}

unsigned fw89_countdown(unsigned seconds, int command, unsigned *duration, bool *running) {
	if (seconds && seconds < 86400) {
		duration_s = seconds;
		left_ms = seconds * 1000;
		counting = false;
	} else if (command == FW89_COUNTDOWN_PAUSE && counting) {
		left_ms = remaining_ms();
		counting = false;
	} else if (command == FW89_COUNTDOWN_START && !counting) {
		expires_ms = fw89_uptime_ms() + (left_ms ? left_ms : duration_s * 1000);
		counting = true;
	}
	if (duration)
		*duration = duration_s;
	if (running)
		*running = counting;
	return (remaining_ms() + 999) / 1000;
}

uint32_t ui_alarm_tick(void) {
	uint32_t next = tick();
	if (counting) {
		uint32_t ms = remaining_ms();
		if (ms)
			next = ui_tick_min(next, ms);
		else if (fw89_alarm_ring_now(ui_tr("countdown.name")) == 0) {
			counting = false;
			left_ms = 0;
		} else
			next = ui_tick_min(next, 1000);
	}
	if (checked >= 0) {
		told_sync();
		enum ui_sysmodal m = ui_sysmodal_get();
		bool off = m == UI_SYS_SHUTDOWN || m == UI_SYS_BATTERY_EMPTY || m == UI_SYS_ALARM_ASK ||
		           (m == UI_SYS_BOOT && !ui_power.alarm_mode);
		next = ui_tick_min(next, ui_reminder_tick(!ringing && !off, in_call()));
		arm();
	}
	return next;
}
