/* SPDX-License-Identifier: MIT */
/*
 * Calendar (apps/organizer/calendar.c) on damaged files: it opens with the events that can be
 * read and keeps the old file.
 *
 *   test_calendar_app WORKDIR
 */
#include <fw89/system/reminder.h>
#include <fw89/clock.h>
#include "sdk_stand_in_edit.h"

static int reads_until_error = -1;

static ssize_t calendar_read(int fd, void *buf, size_t size) {
	if (reads_until_error == 0) {
		errno = EIO;
		return -1;
	}
	if (reads_until_error > 0)
		reads_until_error--;
	return read(fd, buf, size);
}

static bool full; /* /data refuses the next save */
static int replace(const char *path, const void *data, size_t len) {
	return full ? -ENOSPC : fw89_file_replace(path, data, len);
}

#define read              calendar_read
#define fw89_file_replace replace
#include "calendar.c"
#undef read

void fw89_clock_get(struct fw89_date_time *t) {
	*t = (struct fw89_date_time){.year = 2026, .month = 12, .day = 22};
}

int fw89_system_setting_get(enum fw89_system_setting key, int32_t *value) {
	(void)key;
	*value = 1;
	return 0;
}

int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 240;
}

fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s, (void)gap;
	return 0;
}

fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s, (void)parent, (void)flags, (void)gap;
	return 0;
}

fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s, (void)parent, (void)flags, (void)style, (void)color, (void)text;
	return 0;
}

void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s, (void)el, (void)text;
}

void fw89_element_set_color(fw89_screen *s, fw89_element el, enum fw89_color color) {
	(void)s, (void)el, (void)color;
}

static struct fw89_reminder reminders[LIMIT];
static unsigned reminders_n;

int fw89_reminder_replace_all(const struct fw89_reminder *list, unsigned n) {
	memcpy(reminders, list, n * sizeof(*list));
	reminders_n = n;
	return 0;
}

int fw89_contact_search_by_birthday(unsigned month, unsigned d, uint32_t *ids, unsigned max) {
	static const struct {
		unsigned month, day;
		uint32_t id;
	} contacts[] = {{12, 24, 7}, {2, 28, 8}, {2, 29, 9}};
	for (size_t i = 0; i < sizeof(contacts) / sizeof(*contacts); i++)
		if (contacts[i].month == month && contacts[i].day == d) {
			if (max)
				ids[0] = contacts[i].id;
			return 1;
		}
	return 0;
}

int fw89_contact_get(uint32_t id, struct fw89_contact *c) {
	CHECK(id == 7);
	strcpy(c->name, "Ann");
	return 0;
}

static char started[40];
int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}

static char file[200], old[220];

/* Opens the app on n bytes of ev; the events it shows, or its error. */
static int open_with(const void *ev, size_t n, bool *told) {
	write_all(file, ev, n);
	dialog_title = NULL;
	int err = create(&the_app);
	*told = dialog_title != NULL;
	if (err)
		return err;
	fw89_screen_pop(the_app.top);
	return (int)count;
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	work = argv[1];
	char cmd[300];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s/calendar'", work, work);
	CHECK(system(cmd) == 0);
	snprintf(file, sizeof(file), "%s/calendar/events-v2", work);

	static struct event ev[LIMIT + 1], got[LIMIT + 1];
	for (unsigned i = 0; i <= LIMIT; i++) {
		ev[i] = (struct event){.day = (int)(40000 + i), .minute = -1};
		snprintf(ev[i].title, sizeof(ev[i].title), "event %u", i);
	}
	bool told;
	CHECK(open_with(ev, 3 * sizeof(*ev), &told) == 3 && !told);

	/* Each event with a reminder is told to the phone, in its days. */
	CHECK(reminders_n == 3 && reminders[1].day == 40001 - 25567 && reminders[1].minute == -1 &&
	        reminders[1].before == 0 && !strcmp(reminders[1].text, "event 1"));
	CHECK(create(&the_app) == 0);
	draft = events[1];
	draft.remind = -1;
	selected = 1;
	CHECK(store(false) && reminders_n == 2 && !strcmp(reminders[1].text, "event 2"));
	fw89_screen_pop(the_app.top);

	/* The file of an FW89 without reminders: its events get a new one's, and it stays. */
	char v1[220], three[3 * EVENT_V1];
	snprintf(v1, sizeof(v1), "%s/calendar/events-v1", work);
	for (int i = 0; i < 3; i++)
		memcpy(three + i * EVENT_V1, &ev[i], EVENT_V1);
	unlink(file);
	write_all(v1, three, sizeof(three));
	/* A failed read leaves the migration to be retried from the original file. */
	reads_until_error = 1;
	CHECK(create(&the_app) == -EIO && count == 0 && !the_app.top);
	reads_until_error = -1;
	CHECK(access(file, F_OK) == -1 && errno == ENOENT);
	CHECK(read_all(v1, got, sizeof(got)) == sizeof(three) && !memcmp(got, three, sizeof(three)));
	if (the_app.top)
		fw89_screen_pop(the_app.top);
	CHECK(create(&the_app) == 0 && count == 3 && events[2].remind == REMIND && reminders_n == 3);
	CHECK(!strcmp(events[2].title, "event 2") && read_all(v1, got, sizeof(got)) == sizeof(three));
	CHECK(read_all(file, got, sizeof(got)) == 3 * sizeof(*ev));
	fw89_screen_pop(the_app.top);
	/* A partial record at EOF still lets the whole records migrate. */
	unlink(file);
	write_all(v1, three, 2 * EVENT_V1 + 7);
	CHECK(create(&the_app) == 0 && count == 2 && !strcmp(events[1].title, "event 1"));
	CHECK(read_all(file, got, sizeof(got)) == 2 * sizeof(*ev));
	fw89_screen_pop(the_app.top);
	unlink(v1);

	/* Full: the past events are offered, and deleted only when the user agrees; one that repeats stays. */
	const int now = today();
	static struct event all[LIMIT];
	for (unsigned i = 0; i < LIMIT; i++)
		all[i] = (struct event){.day = i < 10 ? now - 1 - (int)i : now + (int)i - 10, .minute = -1, .remind = -1,
		        .repeat = i == 3 ? YEARLY : ONCE, .title = "x"};
	write_all(file, all, LIMIT * sizeof(*ev));
	CHECK(create(&the_app) == 0 && count == LIMIT);
	fw89_screen *before = the_app.top;
	dialog_title = NULL;
	edit(the_app.top, count);
	CHECK(dialog_title && count == LIMIT && the_app.top == before);
	make_room(the_app.top, false);
	CHECK(count == LIMIT && the_app.top == before);
	make_room(the_app.top, true);
	CHECK(count == LIMIT - 9 && read_all(file, got, sizeof(got)) == (LIMIT - 9) * sizeof(*ev));
	for (unsigned i = 0; i < count; i++)
		CHECK(events[i].day >= now || events[i].repeat == YEARLY);
	CHECK(the_app.top != before && selected == count); /* the new event's form */
	while (the_app.top)
		fw89_screen_pop(the_app.top);

	/* A birthday counts and comes first in its day. */
	day = pim_date(2026, 12, 24);
	CHECK(birthdays(day, NULL, 0) == 1 && birthdays(day + 1, NULL, 0) == 0);
	int feb28 = pim_date(2026, 2, 28);
	uint32_t ids[2] = {0};
	CHECK(birthdays(feb28, NULL, 0) == 2);
	CHECK(birthdays(feb28, ids, 1) == 2 && ids[0] == 8 && ids[1] == 0);
	CHECK(birthdays(feb28, ids, 2) == 2 && ids[0] == 8 && ids[1] == 9);
	CHECK(birthdays(pim_date(2028, 2, 28), NULL, 0) == 1);
	CHECK(birthdays(pim_date(2028, 2, 29), NULL, 0) == 1);
	CHECK(create(&the_app) == 0);
	day = pim_date(2026, 12, 24);
	fw89_screen *list = fw89_screen_push(&the_app, &agenda, NULL);
	agenda.build(list);
	CHECK(born_n == 1 && !strcmp(born[0].name, "Ann"));
	choose(list, 0);
	CHECK(!strcmp(started, "contacts show:7"));
	while (the_app.top)
		fw89_screen_pop(the_app.top);

	/* One bad event of three. With no room for the good ones the file stays as it is, and so do
	   the reminders. */
	ev[1].minute = 5000;
	full = true;
	reminders_n = 7;
	last_error[0] = 0;
	CHECK(open_with(ev, 3 * sizeof(*ev), &told) == -EIO && !told && !the_app.top);
	CHECK(!strcmp(last_error, "files.err_phone_full") && reminders_n == 7);
	CHECK(read_all(file, got, sizeof(got)) == 3 * sizeof(*ev) && !memcmp(got, ev, 3 * sizeof(*ev)));
	full = false;
	CHECK(open_with(ev, 3 * sizeof(*ev), &told) == 2 && told);
	snprintf(old, sizeof(old), "%s.damaged1", file);
	CHECK(read_all(old, got, sizeof(got)) == 3 * sizeof(*ev) && !memcmp(got, ev, 3 * sizeof(*ev)));
	CHECK(read_all(file, got, sizeof(got)) == 2 * sizeof(*ev) && !strcmp(got[1].title, "event 2"));
	/* The next start finds a good file. */
	CHECK(create(&the_app) == 0 && count == 2);
	fw89_screen_pop(the_app.top);
	ev[1].minute = -1;

	/* Cut in the middle of an event; too many; nothing readable. Each old file is kept. */
	CHECK(open_with(ev, 2 * sizeof(*ev) + 7, &told) == 2 && told);
	CHECK(open_with(ev, sizeof(ev), &told) == LIMIT && told);
	CHECK(open_with("rubbish", 7, &told) == 0 && told);
	for (int i = 1; i <= 4; i++) {
		snprintf(old, sizeof(old), "%s.damaged%d", file, i);
		CHECK(access(old, F_OK) == 0);
	}
	CHECK(create(&the_app) == 0 && count == 0);
	fw89_screen_pop(the_app.top);

	/* A power cut between the two last steps of a save leaves only the .tmp: it is the calendar. */
	snprintf(old, sizeof(old), "%s.tmp", file);
	unlink(file);
	write_all(old, ev, 3 * sizeof(*ev));
	dialog_title = NULL;
	CHECK(create(&the_app) == 0 && count == 3 && !dialog_title);
	fw89_screen_pop(the_app.top);
	CHECK(access(old, F_OK) && read_all(file, got, sizeof(got)) == 3 * sizeof(*ev));
	/* One that was cut itself was the first save: there was no calendar yet. */
	unlink(file);
	write_all(old, ev, sizeof(*ev) + 7);
	CHECK(create(&the_app) == 0 && count == 0 && !dialog_title);
	fw89_screen_pop(the_app.top);
	CHECK(access(old, F_OK) && access(file, F_OK));

	/* A title's counter counts what its limit does: bytes. */
	unsigned used, limit;
	CHECK(create(&the_app) == 0);
	edit(the_app.top, 0);
	change(the_app.top, 0);
	CHECK(editor_count && editor_count("\u0416\u0416", &used, &limit, NULL) == 0);
	CHECK(used == 4 && limit == sizeof(draft.title) - 1);
	char title[sizeof(draft.title) + 1];
	memset(title, 'x', sizeof(title));
	title[sizeof(title) - 1] = 0;
	CHECK(editor_count(title, &used, &limit, NULL) == -E2BIG && !editor_save(title));
	title[limit] = 0;
	CHECK(editor_count(title, &used, &limit, NULL) == 0 && editor_save(title));
	while (the_app.top)
		fw89_screen_pop(the_app.top);

	/* "Back" asks before it drops a change; without one, or with the old text typed again, it doesn't. */
	const struct fw89_key back = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT};
	const struct fw89_key held_end = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_END};
	write_all(file, ev, 3 * sizeof(*ev));
	CHECK(create(&the_app) == 0 && count == 3);
	edit(the_app.top, 0);
	fw89_screen *shown_form = the_app.top;
	dialog_title = NULL;
	CHECK(!form.key(shown_form, &back) && !form.key(shown_form, &held_end) && !dialog_title);
	change(shown_form, 0);
	CHECK(editor_save("a much longer title"));
	CHECK(form.key(shown_form, &back) && dialog_title && !strcmp(dialog_title, "contacts.discard"));
	dialog_done(shown_form, false);
	CHECK(the_app.top == shown_form && !strcmp(draft.title, "a much longer title"));
	dialog_title = NULL;
	CHECK(form.key(shown_form, &held_end) && dialog_title);
	change(shown_form, 0);
	CHECK(editor_save("event 0"));
	dialog_title = NULL;
	CHECK(!form.key(shown_form, &back) && !dialog_title);
	repeat(shown_form, WEEKLY);
	CHECK(form.key(shown_form, &back) && dialog_title);
	dialog_done(shown_form, true);
	CHECK(the_app.top != shown_form && events[0].repeat == ONCE && !strcmp(events[0].title, "event 0"));
	/* Saved from another day's list: that day stays, unless the date was changed. */
	const struct fw89_key save_key = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT};
	day = events[0].day + 7;
	edit(the_app.top, 0);
	shown_form = the_app.top;
	repeat(shown_form, WEEKLY);
	CHECK(form.key(shown_form, &save_key) && the_app.top != shown_form && day == events[0].day + 7);
	/* A series says that all of it goes. */
	edit(the_app.top, 0);
	shown_form = the_app.top;
	change(shown_form, 5);
	CHECK(!strcmp(dialog_last.title, "cal.delete") && dialog_last.tone == FW89_DIALOG_DANGER &&
	      !strcmp(dialog_last.text, "cal.delete_all"));
	/* 930 is 09:30. */
	change(shown_form, 2);
	sheet_chosen(shown_form, 1);
	CHECK(editor_save("930") && draft.minute == 9 * 60 + 30);
	sheet_chosen(shown_form, 1);
	const char *why = NULL;
	CHECK(!editor_done(the_app.top, "93", &why, NULL) && !editor_done(the_app.top, "960", &why, NULL));
	fw89_screen_pop(the_app.top);
	fw89_screen_pop(shown_form);
	/* A new event. */
	edit(the_app.top, count);
	shown_form = the_app.top;
	dialog_title = NULL;
	CHECK(!form.key(shown_form, &back) && !dialog_title);
	change(shown_form, 0);
	CHECK(editor_save("new") && form.key(shown_form, &back) && dialog_title);
	while (the_app.top)
		fw89_screen_pop(the_app.top);

	printf("test_calendar_app: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
