/* SPDX-License-Identifier: MIT */
/* 7cmOS month cells and organizer views adapted to FW89's local app storage. */
#include <fw89/system/idle.h>
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <fw89/system/reminder.h>
#include <fw89/clock.h>
#include <fw89/fw89.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "events.h"

#define tr fw89_tr
enum {
	LIMIT = 64
};
static struct event events[LIMIT], draft, saved;
static unsigned count, selected;
static int day;
static char path[128];
static const char *const months[] = {"cal.jan", "cal.feb", "cal.mar", "cal.apr", "cal.may",
        "cal.jun", "cal.jul", "cal.aug", "cal.sep", "cal.oct", "cal.nov", "cal.dec"};
static const char *const weekdays[] = {
        "cal.sun", "cal.mon", "cal.tue", "cal.wed", "cal.thu", "cal.fri", "cal.sat"};
static const char *const repeats[] = {
        "cal.once", "cal.daily", "cal.weekly", "cal.monthly", "cal.yearly"};
static const struct fw89_screen_definition agenda, form, week;
static int today(void) {
	struct fw89_date_time now;
	fw89_clock_get(&now);
	return pim_date(now.year, now.month, now.day);
}
static void date_string(char out[16], int value) {
	int y, m, d;
	pim_parts(value, &y, &m, &d);
	snprintf(out, 16, "%02d.%02d.%04d", d, m, y);
}
static void time_string(char out[24], int minute) {
	if (minute < 0)
		snprintf(out, 24, "%s", tr("cal.all_day"));
	else {
		int32_t h24 = 1;
		fw89_system_setting_get(FW89_SYSTEM_SETTING_CLOCK_24H, &h24);
		int hour = minute / 60;
		if (h24)
			snprintf(out, 24, "%02d:%02d", hour, minute % 60);
		else
			snprintf(out, 24, "%d:%02d %s", (hour + 11) % 12 + 1, minute % 60,
			        hour < 12 ? "AM" : "PM");
	}
}
static bool readable(const struct event *e) {
	return e->day >= 0 && e->day < year_start(2201) && e->minute >= -1 && e->minute < 1440 &&
	       e->repeat <= YEARLY && e->remind >= -1 && e->remind <= 1440 && e->title[0] && memchr(e->title, 0, sizeof(e->title));
}
/* The damaged file's name once it was set aside, for the dialog; "" when all was well. */
static char damaged[sizeof(path) + 24];
/* Keeps the damaged file under another name and saves what could be read in its place. If that fails
   it stays the calendar, which would be lost for the next start otherwise. */
static int set_aside(void) {
	struct stat st;
	int n = 1;
	do
		snprintf(damaged, sizeof(damaged), "%s.damaged%d", path, n);
	while (stat(damaged, &st) == 0 && ++n < 10);
	unlink(damaged);
	if (rename(path, damaged)) {
		damaged[0] = 0;
		return -EIO;
	}
	int err = count ? fw89_file_replace(path, events, count * sizeof(*events)) : 0;
	if (err) {
		rename(damaged, path);
		damaged[0] = 0;
	}
	return err;
}
/* Whether a .tmp holds whole events. One that can't be read is kept: load() reports the error. */
static bool complete(const char *tmp, void *ctx) {
	(void)ctx;
	struct event e;
	int fd = open(tmp, O_RDONLY);
	if (fd < 0)
		return true;
	ssize_t n;
	bool good = true;
	while (good && (n = read(fd, &e, sizeof(e))) > 0)
		good = n == sizeof(e) && readable(&e);
	close(fd);
	return good;
}
/* In the phone's memory, as their reminders are: those ring without the card too. */
/* The events of an FW89 without reminders, whose file stays; damaged ones are left out. */
static int load_v1(void) {
	char old[sizeof(path)];
	if (fw89_app_get_file_path("calendar", "events-v1", old, sizeof(old)))
		return -EIO;
	int fd = fw89_file_open_read(old);
	if (fd < 0)
		return fd == -ENOENT ? 0 : fd;
	struct event e = {.remind = REMIND};
	size_t used = 0;
	ssize_t n = 0;
	while (count < LIMIT && (n = read(fd, (char *)&e + used, EVENT_V1 - used)) > 0) {
		used += n;
		if (used < EVENT_V1)
			continue;
		if (readable(&e))
			events[count++] = e;
		used = 0;
	}
	close(fd);
	if (n < 0) {
		count = 0;
		return -EIO;
	}
	return count ? fw89_file_replace(path, events, count * sizeof(*events)) : 0;
}
/* A read error fails; damage doesn't: the calendar opens with the events that are intact. */
static int load(void) {
	count = 0;
	damaged[0] = 0;
	if (fw89_app_get_file_path("calendar", "events-v2", path, sizeof(path)))
		return -EIO;
	int fd = fw89_file_open_legacy(path, complete, NULL);
	if (fd < 0)
		return fd == -ENOENT ? load_v1() : fd;
	size_t used = 0;
	while (used < sizeof(events)) {
		ssize_t n = read(fd, (char *)events + used, sizeof(events) - used);
		if (n <= 0) {
			if (n < 0) {
				close(fd);
				return -EIO;
			}
			break;
		}
		used += n;
	}
	char extra;
	ssize_t more = read(fd, &extra, 1);
	close(fd);
	if (more < 0)
		return -EIO;
	unsigned n = used / sizeof(*events);
	bool bad = more || used % sizeof(*events);
	for (unsigned i = 0; i < n; i++) {
		if (readable(&events[i]))
			events[count++] = events[i];
		else
			bad = true;
	}
	return bad ? set_aside() : 0;
}
/* The phone reminds by itself (fw89/reminder.h). */
static bool remind(void) {
	struct fw89_reminder *list = calloc(LIMIT, sizeof(*list));
	unsigned n = 0;
	if (!list)
		return false;
	for (unsigned i = 0; i < count; i++) {
		const struct event *e = &events[i];
		if (e->remind < 0)
			continue;
		struct fw89_reminder *r = &list[n++];
		r->day = e->day - pim_date(1970, 1, 1);
		r->minute = e->minute;
		r->before = (uint16_t)e->remind;
		r->repeat = e->repeat;
		strcpy(r->text, e->title);
	}
	int err = fw89_reminder_replace_all(list, n);
	free(list);
	return !err;
}
static bool store(bool remove) {
	struct event old = events[selected];
	unsigned n = count;
	if (remove)
		events[selected] = events[--n];
	else {
		events[selected] = draft;
		if (selected == count)
			n++;
	}
	int err = fw89_file_replace(path, events, n * sizeof(*events));
	if (err) {
		events[selected] = old;
		fw89_error_show(tr(err == -ENOSPC ? "files.err_phone_full" : "tools.failed"));
		return false;
	}
	count = n;
	if (!remind())
		fw89_error_show(tr("cal.no_reminder"));
	return true;
}
/* The contacts with a birthday that day; a 29 February's is on the 28th of other years. */
static unsigned birthdays(int value, uint32_t *ids, unsigned max) {
	int y, m, d;
	pim_parts(value, &y, &m, &d);
	if (!ids)
		max = 0;
	int n = fw89_contact_search_by_birthday(m, d, ids, max);
	unsigned have = n > 0 ? n : 0;
	if (m == 2 && d == 28 && month_days(y, m) == 28) {
		unsigned copied = have < max ? have : max;
		n = fw89_contact_search_by_birthday(2, 29, ids ? ids + copied : NULL, max - copied);
		have += n > 0 ? n : 0;
	}
	return have;
}
static unsigned on_day(int value) {
	unsigned n = 0;
	for (unsigned i = 0; i < count; i++)
		n += occurs(&events[i], value);
	return n;
}
static bool past(const struct event *e) {
	return e->repeat == ONCE && e->day < today();
}
static void make_room(fw89_screen *s, bool yes);
static void offer_room(fw89_screen *s) {
	static char text[128];
	unsigned n = 0;
	for (unsigned i = 0; i < count; i++)
		n += past(&events[i]);
	if (!n) {
		fw89_error_show(tr("cal.full"));
		return;
	}
	snprintf(text, sizeof(text), tr("cal.full_past"), n);
	struct fw89_dialog dialog = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = tr("cal.full"),
	        .text = text,
	        .accept_label = tr("files.delete"),
	        .dismiss_label = tr("ui.cancel"),
	        .answered = make_room};
	fw89_dialog_show(s, &dialog);
}
static void edit(fw89_screen *s, unsigned i) {
	if (i >= LIMIT) {
		offer_room(s);
		return;
	}
	selected = i;
	draft = i < count ? events[i] : (struct event){.day = day, .minute = -1, .remind = REMIND};
	saved = draft;
	fw89_screen_push(fw89_screen_app(s), &form, NULL);
}
/* The past events were offered for deletion: then the new one is written. */
static void make_room(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	unsigned n = 0;
	for (unsigned i = 0; i < count; i++)
		if (!past(&events[i])) {
			struct event e = events[n];
			events[n++] = events[i];
			events[i] = e;
		}
	int err = fw89_file_replace(path, events, n * sizeof(*events));
	if (err) {
		fw89_error_show(tr(err == -ENOSPC ? "files.err_phone_full" : "tools.failed"));
		return;
	}
	count = n;
	if (!remind())
		fw89_error_show(tr("cal.no_reminder"));
	fw89_screen_rebuild(s);
	edit(s, count);
}
/* The reminder's choices; an all-day event has three of them. */
static const int16_t befores[] = {-1, 0, 5, 15, 60, 1440};
static const char *const before_keys[] = {"cal.remind_off", "cal.remind_start", "cal.remind_5",
        "cal.remind_15", "cal.remind_60", "cal.remind_day"};
static const char *const all_day_keys[] = {"cal.remind_off", "cal.remind_that", "cal.remind_before"};
static const char *remind_key(void) {
	if (draft.minute < 0)
		return all_day_keys[draft.remind < 0 ? 0 : draft.remind < 1440 ? 1 : 2];
	unsigned i = 0;
	while (i < 5 && befores[i] != draft.remind)
		i++;
	return before_keys[i];
}
static void field(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static const char *const keys[] = {
	        "cal.title", "cal.date", "cal.time", "cal.remind", "cal.repeat", "tools.delete"};
	static char date[16], time[24];
	date_string(date, draft.day);
	time_string(time, draft.minute);
	const char *values[] = {draft.title, date, time, tr(remind_key()), tr(repeats[draft.repeat]), ""};
	r->label = tr(keys[i]);
	r->second_line = values[i];
	r->tail = FW89_ROW_TAIL_ARROW;
	r->label_scrolls = true;
}
static void form_build(fw89_screen *s) {
	fw89_screen_set_title(s, tr(selected == count ? "cal.new_event" : "cal.event"));
	fw89_screen_set_list(s, selected == count ? 5 : 6, FW89_ROW_DOUBLE, field, 0);
	fw89_screen_set_softkeys(s, tr("cal.save"), FW89_ICON_PENCIL_SIMPLE, tr("ui.back"));
}
/* The title's limit is in bytes: a Russian letter takes two. */
static int title_count(const char *value, unsigned *used, unsigned *limit, void *context) {
	(void)context;
	*used = strlen(value);
	*limit = sizeof(draft.title) - 1;
	return *used > *limit ? -E2BIG : 0;
}
static bool entered(fw89_screen *s, const char *value, const char **why, void *context) {
	(void)context;
	unsigned which = (uintptr_t)fw89_screen_data(s);
	*why = tr("cal.invalid");
	if (!which) {
		if (!*value || strlen(value) >= sizeof(draft.title))
			return false;
		strcpy(draft.title, value);
	} else if (which == 2) {
		/* 930 is 09:30. */
		if ((strlen(value) != 3 && strlen(value) != 4) || value[strspn(value, "0123456789")])
			return false;
		int t = atoi(value);
		if (t >= 2400 || t % 100 >= 60)
			return false;
		draft.minute = t / 100 * 60 + t % 100;
	} else {
		int d = pim_parse_date(value);
		if (d < 0) {
			*why = tr("utility.invalid_date");
			return false;
		}
		if (which == 1)
			draft.day = d;
		else
			day = d;
	}
	return true;
}
static void date_editor(fw89_screen *s, unsigned which, int value) {
	int y, m, d;
	pim_parts(value, &y, &m, &d);
	char buf[16];
	snprintf(buf, sizeof(buf), "%02d%02d%04d", d, m, y);
	bool narrow = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200;
	struct fw89_editor_definition ed = {.title = tr(narrow ? "cal.date" : "tools.date_format"),
	        .max_characters = 8,
	        .start_with_digits = true,
	        .done = entered,
	        .text = buf};
	fw89_editor_push(fw89_screen_app(s), &ed, (void *)(uintptr_t)which);
}
static void repeat(fw89_screen *s, int i) {
	if (i >= 0) {
		draft.repeat = i;
		fw89_screen_rebuild(s);
	}
}
static void remind_choice(fw89_screen *s, int i) {
	if (i < 0)
		return;
	draft.remind = draft.minute < 0 ? (i == 2 ? 1440 : i - 1) : befores[i];
	fw89_screen_rebuild(s);
}
static void time_choice(fw89_screen *s, int i) {
	if (i == 0) {
		draft.minute = -1;
		fw89_screen_rebuild(s);
	}
	if (i != 1)
		return;
	int t = draft.minute < 0 ? 540 : draft.minute;
	char buf[16];
	snprintf(buf, sizeof(buf), "%02d%02d", t / 60, t % 60);
	struct fw89_editor_definition ed = {.title = tr("tools.invalid_time"),
	        .max_characters = 4,
	        .start_with_digits = true,
	        .text = buf,
	        .done = entered};
	fw89_editor_push(fw89_screen_app(s), &ed, (void *)2);
}
static void confirm(fw89_screen *s, bool yes) {
	if (yes && store(true))
		fw89_screen_pop(s);
}
static void change(fw89_screen *s, unsigned i) {
	if (!i) {
		struct fw89_editor_definition ed = {
		        .title = tr("cal.title"),
		        .max_characters = sizeof(draft.title) - 1,
		        .text = draft.title,
		        .done = entered,
		        .count = title_count};
		fw89_prose_push(fw89_screen_app(s), &ed, NULL);
	} else if (i == 1)
		date_editor(s, 1, draft.day);
	else if (i == 2) {
		const char *items[] = {tr("cal.all_day"), tr("cal.time")};
		fw89_sheet(s, tr("cal.time"), items, 2, draft.minute >= 0, time_choice);
	} else if (i == 3) {
		const char *const *keys = draft.minute < 0 ? all_day_keys : before_keys;
		const char *items[6];
		unsigned n = draft.minute < 0 ? 3 : 6, now = 0;
		for (unsigned j = 0; j < n; j++) {
			items[j] = tr(keys[j]);
			if (keys[j] == remind_key())
				now = j;
		}
		fw89_sheet(s, tr("cal.remind"), items, n, now, remind_choice);
	} else if (i == 4) {
		const char *items[5];
		for (int j = 0; j < 5; j++)
			items[j] = tr(repeats[j]);
		fw89_sheet(s, tr("cal.repeat"), items, 5, draft.repeat, repeat);
	} else {
		struct fw89_dialog dialog = {.icon = FW89_ICON_TRASH,
		        .tone = FW89_DIALOG_DANGER,
		        .title = tr("cal.delete"),
		        .subject = draft.title,
		        .text = saved.repeat ? tr("cal.delete_all") : NULL,
		        .accept_label = tr("tools.delete"),
		        .dismiss_label = tr("ui.cancel"),
		        .answered = confirm};
		fw89_dialog_show(s, &dialog);
	}
}
static bool changed(void) {
	return draft.day != saved.day || draft.minute != saved.minute || draft.repeat != saved.repeat ||
	       draft.remind != saved.remind || strcmp(draft.title, saved.title);
}
static void discard(fw89_screen *s, bool yes) {
	if (yes)
		fw89_screen_pop(s);
}
static bool form_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if ((k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END) && changed()) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING | FW89_ICON_FILL,
		        .tone = FW89_DIALOG_WARNING,
		        .title = tr("contacts.discard"),
		        .accept_label = tr("contacts.discard_ok"),
		        .dismiss_label = tr("ui.cancel"),
		        .answered = discard};
		fw89_dialog_show(s, &d);
		return true;
	}
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	if (!draft.title[0])
		change(s, 0);
	else if (store(false)) {
		if (draft.day != saved.day)
			day = draft.day;
		fw89_screen_pop(s);
	}
	return true;
}
static const struct fw89_screen_definition form = {
        .id = "event", .build = form_build, .row_chosen = change, .key = form_key};

static uint8_t order[LIMIT];
/* The day's birthdays come first. */
static struct {
	uint32_t id;
	char name[97];
} born[8];
static unsigned born_n;
static void event_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char when[80];
	char time[24];
	if (i < born_n) {
		r->label = born[i].name;
		r->second_line = tr("cal.birthday");
		r->label_scrolls = true;
		return;
	}
	i -= born_n;
	struct event *event = &events[order[i]];
	time_string(time, event->minute);
	snprintf(when, sizeof(when), "%s%s%s", time, event->repeat ? " · " : "",
	        event->repeat ? tr(repeats[event->repeat]) : "");
	r->label = event->title;
	r->second_line = when;
	r->label_scrolls = true;
}
static void list_day(fw89_screen *s) {
	char buf[16];
	date_string(buf, day);
	fw89_screen_set_title(s, buf);
	unsigned n = 0;
	for (unsigned i = 0; i < count; i++)
		if (occurs(&events[i], day)) {
			unsigned j = n++;
			while (j && events[order[j - 1]].minute > events[i].minute) {
				order[j] = order[j - 1];
				j--;
			}
			order[j] = i;
		}
	uint32_t ids[8];
	unsigned found = birthdays(day, ids, 8);
	born_n = 0;
	for (unsigned i = 0; i < found && i < 8; i++) {
		struct fw89_contact c;
		if (fw89_contact_get(ids[i], &c))
			continue;
		born[born_n].id = ids[i];
		strcpy(born[born_n++].name, c.name);
	}
	n += born_n;
	if (n)
		fw89_screen_set_list(s, n, FW89_ROW_DOUBLE, event_row, 0);
	else
		fw89_screen_set_empty_message(s, FW89_ICON_CALENDAR_BLANK, tr("cal.empty"), NULL);
	fw89_screen_set_softkeys(s, tr("tools.new"), n ? FW89_ICON_PENCIL_SIMPLE : FW89_ICON_NONE, tr("ui.back"));
}
static bool add(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	edit(s, count);
	return true;
}
static void choose(fw89_screen *s, unsigned i) {
	if (i < born_n) {
		char arg[24];
		snprintf(arg, sizeof(arg), "show:%u", (unsigned)born[i].id);
		fw89_app_start("contacts", arg);
	} else
		edit(s, order[i - born_n]);
}
static const struct fw89_screen_definition agenda = {
        .id = "agenda", .build = list_day, .row_chosen = choose, .key = add};
static int monday(void) {
	return day - day % 7;
}
static void week_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[40], num[12];
	int value = monday() + i;
	char buf[16];
	date_string(buf, value);
	snprintf(label, sizeof(label), "%s %s", tr(weekdays[pim_weekday(value)]), buf);
	snprintf(num, sizeof(num), "%u", on_day(value) + birthdays(value, NULL, 0));
	r->label = label;
	r->tail = FW89_ROW_TAIL_VALUE;
	r->value = num;
}
static void week_build(fw89_screen *s) {
	fw89_screen_set_title(s, tr("cal.week"));
	int n = year_start(2201) - monday();
	fw89_screen_set_list(s, n < 7 ? n : 7, FW89_ROW_SINGLE, week_row, day % 7);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, tr("ui.back"));
}
static void view_day(fw89_screen *s, unsigned i) {
	day = monday() + i;
	fw89_screen_push(fw89_screen_app(s), &agenda, NULL);
}
static const struct fw89_screen_definition week = {
        .id = "week", .build = week_build, .row_chosen = view_day};

/* Keep the grid while browsing. Its element handles are renewed on every build. */
static fw89_element cells[42], footer;
static int start, end, first, painted_today;
static bool birthday[42];

static int day_color(int value) {
	if (value == day)
		return FW89_COLOR_TEXT_ON_ACCENT;
	if (value == painted_today)
		return FW89_COLOR_SUCCESS;
	if (value < start || value >= end)
		return FW89_COLOR_TEXT_HINT;
	if (birthday[value - first] || on_day(value))
		return FW89_COLOR_ACCENT;
	return value % 7 >= 5 ? FW89_COLOR_WARNING : FW89_COLOR_TEXT;
}

static void show_date(fw89_screen *s, int next) {
	if (next < 0 || next >= year_start(2201))
		return;
	int old = day, now = today();
	day = next;
	if (day < start || day >= end || now != painted_today) {
		int y, m, d;
		pim_parts(day, &y, &m, &d);
		start = day - d + 1;
		end = start + month_days(y, m);
		first = start - start % 7;
		painted_today = now;
		char title[48];
		snprintf(title, sizeof(title), "%s %d", tr(months[m - 1]), y);
		fw89_screen_set_title(s, title);
		for (int i = 0; i < 42; i++) {
			int value = first + i;
			char label[16] = " ";
			birthday[i] = value >= start && value < end && birthdays(value, NULL, 0);
			if (value < year_start(2201)) {
				pim_parts(value, &y, &m, &d);
				/* Today has a color of its own, so a dot tells that it has entries. */
				bool dot = value == now && (birthday[i] || on_day(value));
				snprintf(label, sizeof(label), "%d%s", d, dot ? "·" : "");
			}
			fw89_element_set_text(s, cells[i], label);
			fw89_element_set_color(s, cells[i], day_color(value));
		}
	} else {
		fw89_element_set_color(s, cells[old - first], day_color(old));
		fw89_element_set_color(s, cells[day - first], FW89_COLOR_TEXT_ON_ACCENT);
	}
	char date[16], summary[48];
	date_string(date, day);
	snprintf(summary, sizeof(summary), "%s  ·  %u", day == now ? tr("cal.today") : date,
	        on_day(day) + birthdays(day, NULL, 0));
	fw89_element_set_text(s, footer, summary);
}

static void month(fw89_screen *s) {
	fw89_screen_set_softkeys(s, tr("ui.options"), FW89_ICON_CHECK, tr("ui.back"));
	bool full = fw89_theme_size(FW89_SIZE_SCREEN_W) >= 240;
	bool square = fw89_display_is_square();
	if (square)
		fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_element root = fw89_screen_set_panel(s, square ? FW89_GAP_0 : full ? FW89_GAP_S : FW89_GAP_XS);
	unsigned flags = FW89_ELEMENT_GROW | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_COMPACT;
	for (int w = -1; w < 6; w++) {
		fw89_element row = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_0);
		for (int c = 0; c < 7; c++) {
			if (w < 0) {
				const char *name = tr(weekdays[(c + 1) % 7]);
				char label[16];
				snprintf(label, sizeof(label), "%.*s",
				        full ? 12 : ((unsigned char)*name >= 128 ? 4 : 2), name);
				fw89_panel_add_text(s, row, flags, FW89_TEXT_CAPTION,
				        c >= 5 ? FW89_COLOR_WARNING : FW89_COLOR_TEXT, label);
			} else {
				cells[w * 7 + c] = fw89_panel_add_text(s, row, flags,
				        full ? FW89_TEXT_BODY_STRONG : FW89_TEXT_CAPTION, FW89_COLOR_TEXT, "");
			}
		}
	}
	footer = fw89_panel_add_text(s, root, FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_FILL, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT_SECONDARY, "");
	end = 0;
	show_date(s, day);
}
static void option(fw89_screen *s, int i) {
	switch (i) {
		case 0:
			edit(s, count);
			return;
		case 1:
			fw89_screen_push(fw89_screen_app(s), &week, NULL);
			return;
		case 2:
			show_date(s, today());
			return;
		case 3:
			date_editor(s, 3, day);
			return;
		default:
			return;
	}
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	int next = day;
	if (k->code == FW89_KEY_CODE_STAR || k->code == FW89_KEY_CODE_HASH)
		next = pim_shift_month(day, k->code == FW89_KEY_CODE_STAR ? -1 : 1);
	else
		switch (k->role) {
			case FW89_KEY_ROLE_LEFT:
				next--;
				break;
			case FW89_KEY_ROLE_RIGHT:
				next++;
				break;
			case FW89_KEY_ROLE_UP:
				next -= 7;
				break;
			case FW89_KEY_ROLE_DOWN:
				next += 7;
				break;
			case FW89_KEY_ROLE_CENTER:
				fw89_screen_push(fw89_screen_app(s), &agenda, NULL);
				return true;
			case FW89_KEY_ROLE_SOFT_LEFT: {
				const char *items[] = {
				        tr("cal.new_event"), tr("cal.week"), tr("cal.today"), tr("cal.jump")};
				fw89_sheet(s, tr("ui.options"), items, 4, 0, option);
				return true;
			}
			default:
				return false;
		}
	show_date(s, next);
	return true;
}
static const struct fw89_screen_definition def = {.id = "calendar", .build = month, .key = key};
static int create(fw89_app *app) {
	day = today();
	if (day < 0)
		day = 0;
	int err = load();
	if (err) {
		fw89_error_show(tr(err == -ENOSPC ? "files.err_phone_full" : "tools.failed"));
		return -EIO;
	}
	remind();
	fw89_screen *s = fw89_screen_push(app, &def, NULL);
	if (s && damaged[0]) {
		struct fw89_dialog dialog = {.icon = FW89_ICON_WARNING,
		        .tone = FW89_DIALOG_WARNING,
		        .title = tr("cal.damaged"),
		        .subject = fw89_path_file_name(damaged),
		        .text = tr("cal.damaged_text"),
		        .dismiss_label = tr("ui.ok")};
		fw89_dialog_show(s, &dialog);
	}
	return s ? 0 : -ENOMEM;
}
const struct fw89_app_definition fw89_app_calendar = {.id = "calendar",
        .name = "calendar.name",
        .icon = FW89_ICON_CALENDAR_BLANK,
        .create = create};

FW89_IMAGE_WIDGET(calendar, "reminder", "both", "extras.upcoming");
