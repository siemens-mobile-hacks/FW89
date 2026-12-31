/* SPDX-License-Identifier: MIT */
/*
 * The reminders of appointments and birthdays (fw89/reminder.h; doc/ui/README.md, "Reminders").
 * The Calendar app hands over its appointments, which are kept in a file beside its own; the
 * birthdays are the contacts'. Neither stays in memory: the files are read for the next one that is
 * due and when it is. No name or text of them goes into the log.
 */
#include <fw89/system/app.h>
#include <fw89/system/contacts.h>
#include <fw89/system/fs.h>
#include <fw89/system/reminder.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/reminder.h>
#include <fw89/ui.h>

#include "reminder.h"
#include "reminder_time.h"
#include "sdk_port.h"
#include "ui/core.h"
#include "ui/missed.h"
#include "ui/port.h"
#include "ui/sounds.h"

#define SHOW_MS    45000 /* unanswered; the stock's, as the snooze times are */
#define DUE_MAX    8
#define LOOK_MS    600000 /* the contacts may have been replaced by a PC */
#define SNOOZE_MIN 5

static const uint16_t snoozes[] = {SNOOZE_MIN, 15, 60, 12 * 60, ALARM_DAY};
#define SNOOZES (sizeof(snoozes) / sizeof(snoozes[0]))

/* One that is due: it waits for its turn, shows, or is snoozed. */
struct due {
	int64_t at; /* when it shows, in seconds; 0 in an older file: missed in a phone that wasn't on */
	int32_t day;
	int16_t minute; /* the appointment's; -1: all day */
	uint16_t born;  /* the year, or 0 */
	uint8_t birthday;
	char text[FW89_REMINDER_TEXT];
};

struct due_file {
	uint32_t version;
	uint32_t taken; /* those up to this minute were due: not again after a restart in it */
	uint32_t count;
	struct due due[DUE_MAX];
};

static struct due_file f = {.version = 1};
static bool loaded, shown;
static uint32_t show_end;
static unsigned choice; /* of snoozes */
/* The next one, and what it was found with. */
static struct {
	bool known;
	int64_t after, first;
	int zone;
	uint32_t contacts, at_ms;
	char text[FW89_REMINDER_TEXT_SIZE];
} next;

/* --- The files ------------------------------------------------------------------------------ */

static int path_of(const char *name, char path[128]) {
	return fw89_app_get_file_path("calendar", name, path, 128);
}

static bool text_ok(const char *s) {
	return *s && memchr(s, 0, FW89_REMINDER_TEXT);
}

static bool list_ok(const struct fw89_reminder *r, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		if (r[i].minute < -1 || r[i].minute >= ALARM_DAY || r[i].before > REMINDER_BEFORE_MAX ||
		        r[i].repeat > FW89_REMINDER_YEARLY || !text_ok(r[i].text))
			return false;
	return n <= FW89_REMINDERS;
}

/* Up to len bytes of a file, or a negative errno; a file that is longer is none of ours. */
static ssize_t read_bounded(int fd, void *buf, size_t len) {
	if (fd < 0)
		return fd;
	size_t used = 0;
	char extra;
	for (;;) {
		ssize_t n = used < len ? read(fd, (char *)buf + used, len - used) : read(fd, &extra, 1);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0 || used == len) {
			int err = n < 0 ? -errno : n ? -EBADMSG : 0;
			close(fd);
			return err ? err : (ssize_t)used;
		}
		used += (size_t)n;
	}
}

static ssize_t read_all(const char *name, void *buf, size_t len,
        bool (*valid)(const char *, void *)) {
	char path[128];
	int err = path_of(name, path);
	return err ? err : read_bounded(fw89_file_open_legacy(path, valid, buf), buf, len);
}

static bool due_ok(const struct due_file *d, ssize_t n) {
	if (n != sizeof(*d) || d->version != f.version || d->count > DUE_MAX)
		return false;
	for (unsigned i = 0; i < d->count; i++)
		if (!text_ok(d->due[i].text))
			return false;
	return true;
}

static bool due_complete(const char *path, void *buf) {
	return due_ok(buf, read_bounded(open(path, O_RDONLY), buf, sizeof(struct due_file)));
}

/* A count at the end distinguishes a complete replacement from a cut between records.
   Older live files contain just the records. */
#define LIST_END  UINT32_C(0x524d0000)
#define LIST_SIZE (FW89_REMINDERS * sizeof(struct fw89_reminder) + sizeof(uint32_t))

static int list_count(const struct fw89_reminder *list, ssize_t n, bool legacy) {
	if (n < 0 || (size_t)n > LIST_SIZE)
		return -1;
	unsigned count = (size_t)n / sizeof(*list);
	size_t bytes = count * sizeof(*list);
	if ((size_t)n == bytes + sizeof(uint32_t)) {
		uint32_t end;
		memcpy(&end, list + count, sizeof(end));
		if (end != LIST_END + count)
			return -1;
	} else if (!legacy || (size_t)n != bytes) {
		return -1;
	}
	return list_ok(list, count) ? (int)count : -1;
}

static bool list_complete(const char *path, void *buf) {
	return list_count(buf, read_bounded(open(path, O_RDONLY), buf, LIST_SIZE), false) >= 0;
}

/* The appointments, to be freed; NULL without any. */
static struct fw89_reminder *list_read(unsigned *count) {
	struct fw89_reminder *list = malloc(LIST_SIZE);
	ssize_t n = list ? read_all("reminders", list, LIST_SIZE, list_complete) : -ENOMEM;
	int found = list_count(list, n, true);
	*count = found > 0 ? (unsigned)found : 0;
	if (*count)
		return list;
	free(list);
	return NULL;
}

static void load(void);
static void save(void);

static void forget(unsigned i) {
	memmove(&f.due[i], &f.due[i + 1], (--f.count - i) * sizeof(f.due[0]));
}

/* A snoozed one goes with its appointment, or when that was changed. */
static void match_due(const struct fw89_reminder *list, unsigned count) {
	unsigned had = f.count;
	for (unsigned i = shown; i < f.count;) {
		const struct due *d = &f.due[i];
		unsigned j = 0;
		while (!d->birthday && j < count &&
		        (list[j].minute != d->minute || strcmp(list[j].text, d->text) ||
		                reminder_next_day(&list[j], d->day) != d->day))
			j++;
		if (d->birthday || j < count)
			i++;
		else
			forget(i);
	}
	if (f.count != had)
		save();
}

int fw89_reminder_replace_all(const struct fw89_reminder *list, unsigned count) {
	char path[128];
	unsigned old_n;
	if (UI_SHELL_ONLY)
		return -ENOSYS;
	if (count > FW89_REMINDERS || !list_ok(list, count))
		return -EINVAL;
	struct fw89_reminder *old = list_read(&old_n);
	bool same = old_n == count && (!count || !memcmp(old, list, count * sizeof(*list)));
	int err = same ? 0 : path_of("reminders", path);
	if (!same && !err) {
		uint32_t end = LIST_END + count;
		size_t bytes = count * sizeof(*list);
		if (!old)
			old = malloc(bytes + sizeof(end));
		if (!old)
			return -ENOMEM;
		if (count)
			memcpy(old, list, bytes);
		memcpy(old + count, &end, sizeof(end));
		err = fw89_file_replace(path, old, bytes + sizeof(end));
	}
	free(old);
	next.known = false;
	if (!err) {
		ui_sdk_notify(FW89_EVENT_SCHEDULE);
		load();
		match_due(list, count);
		if (!same)
			ui_alarm_told_new();
	}
	return err;
}

static void missed(const struct due *d);

static void load(void) {
	if (loaded)
		return;
	loaded = true;
	static struct due_file d;
	if (!due_ok(&d, read_all("reminded", &d, sizeof(d), due_complete)))
		return;
	f = d;
	f.count = 0;
	for (unsigned i = 0; i < d.count; i++)
		if (d.due[i].at)
			f.due[f.count++] = d.due[i];
		else
			missed(&d.due[i]);
	if (f.count != d.count) {
		ui_missed_save();
		save();
	} else if (f.count) {
		ui_status_changed();
	}
}

static void save(void) {
	ui_sdk_notify(FW89_EVENT_SCHEDULE);
	char path[128];
	memset(&f.due[f.count], 0, (DUE_MAX - f.count) * sizeof(f.due[0]));
	int err = path_of("reminded", path);
	if (!err)
		err = fw89_file_replace(path, &f, sizeof(f));
	if (err)
		printf("ui: the reminders' state isn't saved: %d\n", err);
	ui_status_changed(); /* the idle screen's widget */
}

/* --- When they are due ----------------------------------------------------------------------- */

struct search {
	int64_t after, until; /* until: they are taken; -1: only the first is looked for */
	int64_t first;
	uint32_t contact;
	char text[FW89_REMINDER_TEXT_SIZE];
	struct hit {
		struct due due;
		uint32_t contact; /* whose birthday it is, or 0 */
	} *hits;
	unsigned n, cap;
	unsigned lost; /* no memory for them */
};

static void look(struct search *s, const struct fw89_reminder *r, uint32_t contact) {
	int32_t day;
	int64_t at = reminder_due(r, s->after, ui_zone_offset, &day);
	if (at < 0)
		return;
	int32_t later_day;
	for (int64_t later; s->until >= 0 &&
	        (later = reminder_due(r, at, ui_zone_offset, &later_day)) >= 0 && later <= s->until;)
		at = later, day = later_day;
	if (s->until < 0) {
		if (s->first < 0 || at < s->first) {
			s->first = at;
			s->contact = contact;
			snprintf(s->text, sizeof(s->text), "%s", r->text);
		}
	} else if (at <= s->until) {
		if (s->n == s->cap) {
			struct hit *more = realloc(s->hits, (s->cap + DUE_MAX) * sizeof(*more));
			if (!more) {
				s->lost++;
				return;
			}
			s->hits = more;
			s->cap += DUE_MAX;
		}
		struct due *d = &s->hits[s->n].due;
		*d = (struct due){.at = at * 60, .day = day, .minute = r->minute, .birthday = contact != 0};
		snprintf(d->text, sizeof(d->text), "%s", r->text);
		s->hits[s->n++].contact = contact;
	}
}

static void look_birthday(uint32_t id, const struct fw89_birthday *b, void *ctx) {
	/* 1972 has a 29 February. */
	const struct fw89_reminder r = {.day = reminder_days(1972, b->month, b->day),
	        .minute = b->remind_at_minute,
	        .repeat = FW89_REMINDER_YEARLY};
	look(ctx, &r, id);
}

static void search(struct search *s) {
	unsigned n;
	struct fw89_reminder *list = list_read(&n);
	for (unsigned i = 0; i < n; i++)
		look(s, &list[i], 0);
	free(list);
	sdk_birthdays(look_birthday, s);
}

int64_t ui_reminder_first(int64_t after) {
	int zone = ui_zone_offset(after);
	if (next.known && after >= next.after && (next.first < 0 || after < next.first) &&
	        zone == next.zone && fw89_contact_generation() == next.contacts &&
	        ui_ms() - next.at_ms < LOOK_MS)
		return next.first;
	struct search s = {.after = after, .until = -1, .first = -1};
	search(&s);
	next.known = true;
	next.after = after;
	next.first = s.first;
	struct fw89_contact c;
	if (s.contact && !fw89_contact_get(s.contact, &c))
		snprintf(s.text, sizeof(s.text), "%s", c.name);
	memcpy(next.text, s.text, sizeof(next.text));
	next.zone = zone;
	next.contacts = fw89_contact_generation();
	next.at_ms = ui_ms();
	return s.first;
}

static void missed(const struct due *d) {
	struct missed_item it = {.kind = d->birthday ? MISSED_BIRTHDAY : MISSED_REMINDER,
	        .day = d->day,
	        .minute = d->birthday ? -1 : d->minute};
	snprintf(it.text, sizeof(it.text), "%s", d->text);
	ui_missed_add(&it);
}

bool ui_reminder_take(int64_t after, int64_t at, int64_t before) {
	load();
	if (f.taken > after && f.taken <= at)
		after = f.taken;
	int64_t first = ui_reminder_first(after);
	if (first < 0 || first > at)
		return false;
	struct search s = {.after = after, .until = at};
	search(&s);
	ui_missed_more(s.lost);
	for (unsigned i = 0; i < s.n; i++) {
		struct due *d = &s.hits[i].due;
		const uint32_t id = s.hits[i].contact;
		struct fw89_contact c;
		struct fw89_birthday b;
		if (d->birthday) {
			if (fw89_contact_get(id, &c) || fw89_contact_birthday(id, &b))
				continue;
			d->born = b.year;
			snprintf(d->text, sizeof(d->text), "%s", c.name);
		}
		if (d->at <= before * 60 || f.count == DUE_MAX)
			missed(d);
		else
			f.due[f.count++] = *d;
	}
	free(s.hits);
	f.taken = (uint32_t)at;
	next.known = false;
	ui_missed_save();
	save();
	return true;
}

void ui_reminder_moved(int64_t seconds) {
	load();
	for (unsigned i = 0; i < f.count; i++)
		f.due[i].at += seconds;
	if (f.count)
		save();
}

int64_t ui_reminder_snoozed(void) {
	int64_t first = -1, now = ui_alarm_now();
	for (unsigned i = 0; i < f.count; i++)
		if (f.due[i].at > now && (first < 0 || f.due[i].at < first))
			first = f.due[i].at;
	return first;
}

int64_t ui_reminder_next(int64_t after) {
	int64_t first = ui_reminder_first(after), snoozed = ui_reminder_snoozed();
	if (snoozed >= 0 && (first < 0 || snoozed / 60 < first))
		first = snoozed / 60;
	return first;
}

/* The contact may have been deleted, or its birthday changed. */
static bool birthday_is(const struct due *d) {
	uint32_t ids[FW89_REMINDERS];
	struct fw89_contact c;
	int y;
	unsigned m, day, n = 0;
	reminder_date(d->day, &y, &m, &day);
	for (int leap = 0; leap <= (m == 2 && day == 28); leap++) {
		int more = fw89_contact_search_by_birthday(m, day + (unsigned)leap, ids + n, FW89_REMINDERS - n);
		if (more < 0)
			return true; /* the contacts can't be read */
		n += (unsigned)more < FW89_REMINDERS - n ? (unsigned)more : FW89_REMINDERS - n;
	}
	for (unsigned i = 0; i < n; i++) {
		char text[FW89_REMINDER_TEXT];
		if (fw89_contact_get(ids[i], &c))
			continue;
		snprintf(text, sizeof(text), "%s", c.name);
		if (!strcmp(text, d->text))
			return true;
	}
	return n == FW89_REMINDERS;
}

/* The one to show, which the list then has first. */
static bool bring(void) {
	int64_t now = ui_alarm_now();
	load();
	for (unsigned i = 0; i < f.count; i++) {
		if (f.due[i].at > now + 2 * 86400)
			f.due[i].at = now; /* the clock was set back */
		if (f.due[i].at <= now) {
			struct due d = f.due[i];
			if (d.birthday && !birthday_is(&d)) {
				forget(i--);
				save();
				continue;
			}
			memmove(&f.due[1], &f.due[0], i * sizeof(d));
			f.due[0] = d;
			return true;
		}
	}
	return false;
}

bool ui_reminder_waits(void) {
	return bring();
}

/* --- The dialog ----------------------------------------------------------------------------- */

bool ui_reminder_shown(void) {
	return shown;
}

void ui_reminder_when(char *buf, size_t len, int32_t day, int minute) {
	int64_t now = ui_alarm_now() / 60;
	char time[16] = "";
	int y;
	unsigned m, d;
	reminder_date(day, &y, &m, &d);
	if (day == (int32_t)((now + ui_zone_offset(now)) / ALARM_DAY))
		snprintf(buf, len, "%s", ui_tr("cal.today"));
	else
		snprintf(buf, len, "%02u.%02u.%04d", d, m, y);
	if (minute >= 0)
		ui_time_text(time, sizeof(time), minute / 60, minute % 60);
	size_t n = strlen(buf);
	snprintf(buf + n, len - n, "%s%s", time[0] ? ", " : "", time);
}

void ui_reminder_card(struct ui_reminder_card *out) {
	const struct due *d = &f.due[0];
	int y;
	unsigned m, day;
	char when[24] = "";
	reminder_date(d->day, &y, &m, &day);
	out->title = d->text;
	if (d->birthday) {
		if (d->born)
			snprintf(when, sizeof(when), "%02u.%02u.%04u", day, m, d->born);
		snprintf(out->when, sizeof(out->when), "%s%s%s", ui_tr("reminder.birthday"),
		        d->born ? ": " : "", d->born ? when : "");
	} else {
		ui_reminder_when(out->when, sizeof(out->when), d->day, d->minute);
	}
	unsigned min = snoozes[choice];
	if (min < 60)
		fw89_trn("alarm.minutes", (long)min, out->again, sizeof(out->again));
	else
		snprintf(out->again, sizeof(out->again), "%s",
		        ui_tr(min == 60            ? "reminder.hour"
		              : min < ALARM_DAY    ? "reminder.hours12"
		                                   : "reminder.day"));
}

static void hide(void) {
	shown = false;
	ui_alarm_close();
}

static void answered(bool snooze, unsigned min) {
	if (snooze)
		f.due[0].at = ui_alarm_now() + min * 60;
	else
		forget(0);
	save();
	hide();
}

void ui_reminder_hide(bool call) {
	if (!shown)
		return;
	if (call)
		answered(true, SNOOZE_MIN);
	else
		shown = false; /* the alarm has the dialog now */
}

void ui_reminder_key(const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return;
	ui_ring_alarm(false);
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_RIGHT:
		case FW89_KEY_ROLE_END:
			answered(false, 0);
			return;
		case FW89_KEY_ROLE_SOFT_LEFT:
		case FW89_KEY_ROLE_CENTER:
			answered(true, snoozes[choice]);
			return;
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_DOWN:
			choice = choice ? choice - 1 : SNOOZES - 1;
			break;
		case FW89_KEY_ROLE_RIGHT:
		case FW89_KEY_ROLE_UP:
			choice = (choice + 1) % SNOOZES;
			break;
		default:
			return;
	}
	ui_sysmodal_show(UI_SYS_ALARM, 0);
}

/* Nobody answered. */
static void unanswered(void) {
	missed(&f.due[0]);
	ui_missed_save();
	answered(false, 0);
}

uint32_t ui_reminder_tick(bool free, bool in_call) {
	load();
	if (in_call)
		ui_reminder_hide(true); /* one that was silenced: the call didn't end its sound */
	if (shown) {
		uint32_t left = ui_tick_until(show_end);
		if (ui_sysmodal_get() != UI_SYS_ALARM) {
			shown = false; /* the phone goes off, or on charging */
			ui_ring_alarm(false);
		} else if (left) {
			return left;
		} else {
			unanswered();
			return 0;
		}
	}
	if (!free)
		return UI_TICK_NONE;
	if (bring()) {
		if (in_call) {
			ui_ring_alarm_in_call();
			ui_toast_show(f.due[0].text, FW89_ICON_CALENDAR_BLANK);
			f.due[0].at = ui_alarm_now() + SNOOZE_MIN * 60;
			save();
			return 0;
		}
		choice = f.due[0].birthday ? SNOOZES - 1 : 0;
		shown = true;
		show_end = ui_ms() + SHOW_MS;
		ui_alarm_show();
		ui_ring_reminder();
		return 0;
	}
	int64_t at = ui_reminder_snoozed(), now = ui_alarm_now();
	return at < 0 ? UI_TICK_NONE : at - now > LOOK_MS / 1000 ? LOOK_MS : (uint32_t)(at - now) * 1000u;
}

int fw89_reminder_get_next(struct fw89_next_reminder *out) {
	if (!out)
		return -EINVAL;
	load();
	int64_t now = ui_alarm_now();
	int64_t at = ui_reminder_first(now / 60) * 60;
	const char *text = next.text;
	for (unsigned i = 0; i < f.count; i++) {
		if (f.due[i].at > now && (at < 0 || f.due[i].at < at)) {
			at = f.due[i].at;
			text = f.due[i].text;
		}
	}
	if (at < 0)
		return -ENOENT;
	if (at > UINT32_MAX)
		return -EOVERFLOW;
	out->unix_time = (uint32_t)at;
	snprintf(out->text, sizeof(out->text), "%s", text);
	return 0;
}
