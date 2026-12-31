/* SPDX-License-Identifier: MIT */
#include <fw89/system/clock.h>
#include <fw89/system/app.h>
#include <fw89/system/fs.h>
#include <fw89/clock.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/timer.h>
#include <fw89/ui.h>

#include "reminder.h"
#include "ui/core.h"
#include "ui/missed.h"

#define ITEMS_MAX 16
#define MAGIC     0x3153494du /* "MIS1" */

struct missed_file {
	uint32_t magic, check;
	uint32_t calls, called; /* how many, and when the last one was */
	char number[FW89_PHONE_NUMBER_MAX + 1];
	uint32_t more; /* items that had no room */
	uint32_t count;
	struct missed_item items[ITEMS_MAX];
};
#define SIZE(n) (offsetof(struct missed_file, items) + (n) * sizeof(struct missed_item))

static struct missed_file *f; /* NULL while nothing waits */
static bool loaded, unsaved;
static bool call_shown, item_shown;
static uint32_t more_shown; /* the item's notice only counts so many; 0: it is of the first item */

unsigned ui_missed_count(void) {
	return f ? f->calls + f->count + f->more : 0;
}
static uint32_t check(const struct missed_file *d) {
	const uint8_t *p = (const uint8_t *)d;
	uint32_t v = 2166136261u;
	for (size_t i = offsetof(struct missed_file, calls); i < SIZE(d->count); i++)
		v = (v ^ p[i]) * 16777619u;
	return v;
}

static bool read_file(int fd, struct missed_file *d) {
	ssize_t n = read(fd, d, sizeof(*d));
	close(fd);
	if (n < (ssize_t)SIZE(0) || d->magic != MAGIC || d->count > ITEMS_MAX ||
	        n != (ssize_t)SIZE(d->count) || d->check != check(d) ||
	        !memchr(d->number, 0, sizeof(d->number)))
		return false;
	for (unsigned i = 0; i < d->count; i++)
		if (d->items[i].kind >= MISSED_KINDS || !memchr(d->items[i].text, 0, FW89_REMINDER_TEXT))
			return false;
	return true;
}

static bool complete(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);
	return fd >= 0 && read_file(fd, ctx);
}

static int path_of(char path[128]) {
	return fw89_app_get_file_path("missed", "unseen", path, 128);
}

static bool empty(void) {
	return !f || !(f->calls || f->count || f->more);
}

static void drop_empty(void) {
	if (!empty())
		return;
	free(f);
	f = NULL;
}

static void load(void) {
	char path[128];
	if (loaded)
		return;
	loaded = true;
	if (!f)
		f = malloc(sizeof(*f));
	if (!f)
		return;
	int fd = path_of(path) ? -1 : fw89_file_open_legacy(path, complete, f);
	if (fd < 0 || !read_file(fd, f))
		memset(f, 0, sizeof(*f));
	drop_empty();
}

static bool room(void) {
	load();
	if (!f)
		f = calloc(1, sizeof(*f));
	return f;
}

void ui_missed_save(void) {
	static const struct missed_file none;
	char path[128];
	if (!unsaved)
		return;
	unsaved = false;
	struct missed_file *d = f;
	struct missed_file head = none;
	if (empty())
		d = &head;
	d->magic = MAGIC;
	d->check = check(d);
	int err = path_of(path);
	if (!err)
		err = fw89_file_replace(path, d, SIZE(d->count));
	if (err)
		printf("ui: what was missed isn't saved: %d\n", err);
	drop_empty();
}

/* --- The notices ---------------------------------------------------------------------------- */

static void show(void);

static void calls_read(void) {
	call_shown = false;
	if (f)
		f->calls = 0;
	unsaved = true;
	ui_missed_save();
	ui_status_changed(); /* the idle screen's count */
}

static void item_read(void) {
	item_shown = false;
	if (f && more_shown)
		f->more -= more_shown;
	else if (f && f->count)
		memmove(&f->items[0], &f->items[1], --f->count * sizeof(f->items[0]));
	unsaved = true;
	ui_missed_save();
	ui_status_changed();
	show();
}

static void calls_show(void) {
	fw89_app_start("calls", "missed");
}

static bool have_calls(void) {
	const struct fw89_app_definition *def;
	for (unsigned i = 0; (def = fw89_app_at(i)); i++)
		if (!strcmp(def->id, "calls"))
			return true;
	return false;
}

/* One notice for all calls until it is read: how many, and the last one. */
static void show_calls(void) {
	char name[97] = "", when[64], count[64] = "", text[320];
	if (!UI_SHELL_ONLY && f->number[0])
		fw89_contact_find_by_number(f->number, NULL, name, sizeof(name));
	fw89_format_message_time(f->called, when, sizeof(when));
	char *clock = strrchr(when, ',');
	if (clock)
		*clock = '\0', clock += 2;
	if (f->calls > 1)
		snprintf(count, sizeof(count), ui_tr("ui.call_missed_count"), (unsigned)f->calls);
	snprintf(text, sizeof(text), "%s%s%s\n%s%s%s%s%s", name, name[0] ? "\n" : "",
	        f->number[0] ? f->number : ui_tr("ui.call_anonymous"), clock ? clock : "",
	        clock ? ", " : "", when, count[0] ? "\n" : "", count);
	call_shown = ui_notice_keep(ui_tr("ui.call_missed"), text,
	        have_calls() ? ui_tr("calls.show") : NULL, calls_show, calls_read);
}

static void show_item(void) {
	static const char *const titles[MISSED_KINDS] = {
	        "alarm.missed", "reminder.missed", "reminder.birthday"};
	char when[64], text[FW89_REMINDER_TEXT + sizeof(when) + 4];
	more_shown = f->count ? 0 : f->more;
	if (more_shown) {
		fw89_trn("reminder.more", (long)f->more, text, sizeof(text));
		item_shown = ui_notice_keep(ui_tr("reminder.missed"), text, NULL, NULL, item_read);
		return;
	}
	const struct missed_item *it = &f->items[0];
	if (it->kind == MISSED_ALARM) {
		char today[64];
		/* On the day itself the short form is the time, later on a date without it. */
		fw89_format_date_time_short(it->at, today, sizeof(today));
		fw89_format_message_time(it->at, when, sizeof(when));
		snprintf(text, sizeof(text), "%s%s%s", strchr(today, ':') ? today : when,
		        it->text[0] ? "  " : "", it->text);
	} else {
		ui_reminder_when(when, sizeof(when), it->day, it->minute);
		snprintf(text, sizeof(text), "%s\n%s", it->text, when);
	}
	item_shown = ui_notice_keep(ui_tr(titles[it->kind]), text, NULL, NULL, item_read);
}

static void show(void) {
	if (ui_power.starting || ui_power.alarm_mode || ui_power.charge_mode)
		return;
	load();
	if (!f)
		return;
	if (f->calls && !call_shown)
		show_calls();
	if ((f->count || f->more) && !item_shown)
		show_item();
}

void ui_missed_tick(void) {
	show();
}

/* --- What is missed ------------------------------------------------------------------------- */

void ui_missed_call(const char *number, uint32_t when) {
	if (!room())
		return;
	f->calls++;
	f->called = when;
	snprintf(f->number, sizeof(f->number), "%s", number);
	unsaved = true;
	ui_missed_save();
	call_shown = false; /* the notice gets the new text */
	show();
}

void ui_missed_more(unsigned n) {
	if (!n || !room())
		return;
	f->more += n;
	unsaved = true;
}

void ui_missed_add(const struct missed_item *item) {
	if (!room())
		return;
	for (unsigned i = 0; i < f->count; i++) {
		const struct missed_item *h = &f->items[i];
		if (h->kind == item->kind && h->at == item->at && h->day == item->day &&
		        h->minute == item->minute && !strcmp(h->text, item->text))
			return;
	}
	if (f->count == ITEMS_MAX)
		f->more++;
	else
		f->items[f->count++] = *item;
	unsaved = true;
}
