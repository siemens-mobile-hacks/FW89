/* SPDX-License-Identifier: MIT */
/*
 * Notes (apps/notes/notes.c) with more than one editor open: Calculator sends notes while another
 * is edited, and each is saved in its own file. Saves cut by a power loss. Notes that SDK 1.1 kept on
 * the memory card come to the phone, also after a cut in between. The pinned note, the way out of a
 * search, and a full phone.
 *
 *   test_notes WORKDIR
 */
#include <sys/wait.h>

#include "sdk_stand_in_edit.h"

#undef FW89_FOLDER_CARD
#define FW89_FOLDER_CARD card_root
static char card_root[100];
static bool full;      /* /data refuses the next save */
static int steps = -1; /* changes of files until the power is cut */
static void step(void) {
	if (steps >= 0 && !steps--)
		_exit(0);
}
static int replace(const char *path, const void *data, size_t len) {
	step();
	return full ? -ENOSPC : fw89_file_replace(path, data, len);
}
static int remove_file(const char *path) {
	step();
	return unlink(path);
}
#include <fw89/system/idle.h>
#define fw89_file_replace replace
#define unlink            remove_file
#include "notes.c"
#undef unlink

static enum fw89_idle_widget widget;
enum fw89_idle_widget fw89_idle_get(bool top) {
	return top ? FW89_IDLE_NONE : widget;
}

static bool is(unsigned id, const char *want) {
	char file[128], got[NOTE_BYTES + 1] = "";
	CHECK(path(file, id) == 0);
	read_all(file, got, NOTE_BYTES);
	return !strcmp(got, want);
}

static char phone_dir[260], card_dir[130];

/* Empties the phone and the card. */
static void fresh(void) {
	char cmd[1100];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' '%s' && mkdir -p '%s' '%s'", phone_dir, card_root,
	        phone_dir, card_dir);
	CHECK(system(cmd) == 0);
	work = phone_dir;
}
static fw89_screen *open_notes(void) {
	CHECK(fw89_app_notes.create(&the_app) == 0);
	return the_app.top;
}
static void write_note(const char *value) {
	fw89_app_notes.open(&the_app, value);
	CHECK(editor_save(value));
}
static unsigned listed(const char *title) {
	unsigned n = 0;
	for (unsigned i = 0; i < count; i++)
		n += !strcmp(notes[i].title, title);
	return n;
}
static void choose_note(fw89_screen *list, const char *title, int action) {
	for (unsigned i = 0; i < count; i++)
		if (!strcmp(notes[i].title, title)) {
			activate(list, i);
			sheet_chosen(list, action);
			return;
		}
	CHECK(!"no such note");
}

/* A power cut before the last step of a save: the old file is gone, the new one is "<name>.~fw". */
static void test_cut(void) {
	fresh();
	fw89_screen *list = open_notes();
	write_note("zero");
	write_note("one");
	char file[128], ready[140];
	CHECK(path(file, 0) == 0);
	snprintf(ready, sizeof(ready), "%s.~fw", file);
	CHECK(rename(file, ready) == 0 && taken(0));
	fw89_screen_rebuild(list);
	CHECK(count == 2 && listed("zero") && is(0, "zero") && access(ready, F_OK));
	CHECK(rename(file, ready) == 0);
	write_note("two");
	CHECK(count == 3 && is(0, "zero") && is(1, "one") && is(2, "two"));
	/* Cut before that step, in a note's first save, it is none yet. */
	CHECK(path(file, 3) == 0);
	snprintf(ready, sizeof(ready), "%s.~fw.tmp", file);
	write_all(ready, "thr", 3);
	fw89_screen_rebuild(list);
	CHECK(count == 3);
	write_note("three");
	CHECK(count == 4 && is(3, "three"));
	fw89_screen_pop(list);
}

static char *on_card(const char *name) {
	static char file[200];
	snprintf(file, sizeof(file), "%s/%s", card_dir, name);
	return file;
}
static void put(const char *name, const char *value) {
	write_all(on_card(name), value, strlen(value));
}
static bool there(const char *name) {
	return !access(on_card(name), F_OK);
}
static int phone_pin(void) {
	char file[128];
	CHECK(pin_path(file) == 0);
	return pinned(file);
}
/* Two of the phone's notes, and five on the card: of three numbers that are free and two that aren't. */
static void both(void) {
	static const unsigned char pin = 3;
	char file[140];
	fresh();
	CHECK(path(file, 0) == 0);
	write_all(file, "phone zero", 10);
	CHECK(path(file, 3) == 0);
	strcat(file, ".~fw");
	write_all(file, "phone three", 11);
	put("0.txt", "card zero");
	put("1.txt", "card one");
	put("2.txt.~fw", "card two");
	put("3.txt", "card three");
	put("7.txt", "card seven");
	write_all(on_card("pin"), &pin, 1);
}
static void test_take_over(void) {
	both();
	fw89_screen *list = open_notes();
	CHECK(count == 7 && is(0, "phone zero") && is(3, "phone three"));
	CHECK(is(1, "card one") && is(2, "card two") && is(7, "card seven"));
	CHECK(is(4, "card zero") && is(5, "card three") && phone_pin() == 5);
	CHECK(rmdir(card_dir) == 0);
	fw89_screen_pop(list);
	/* Once: what is deleted or changed afterwards stays so, and a new note is the phone's. */
	CHECK(mkdir(card_dir, 0777) == 0);
	list = open_notes();
	choose_note(list, "card one", 1);
	dialog_done(list, true);
	write_note("new");
	CHECK(count == 7 && is(1, "new") && rmdir(card_dir) == 0);
	fw89_screen_pop(list);

	/* The phone's own pin stays, and without one on the card there is none. */
	both();
	char file[128];
	unsigned char value = 0;
	CHECK(pin_path(file) == 0);
	write_all(file, &value, 1);
	fw89_screen_pop(open_notes());
	CHECK(phone_pin() == 0 && !there("pin"));
	both();
	CHECK(unlink(on_card("pin")) == 0);
	fw89_screen_pop(open_notes());
	CHECK(phone_pin() == -1);

	/* No room: all wait on the card. */
	both();
	full = true;
	list = open_notes();
	CHECK(count == 2 && there("0.txt") && there("1.txt") && there("2.txt.~fw") &&
	      there("3.txt") && there("pin"));
	full = false;
	fw89_screen_pop(list);
	list = open_notes();
	CHECK(count == 7 && phone_pin() == 5 && rmdir(card_dir) == 0);
	fw89_screen_pop(list);

	/* One number is free: the next waits, and what isn't a whole note stays on the card. */
	fresh();
	for (unsigned id = 0; id < MAX_NOTES; id++) {
		CHECK(path(file, id) == 0);
		if (id != 100)
			write_all(file, "p", 1);
	}
	put("5.txt", "card five");
	put("6.txt", "card six");
	char big[NOTE_BYTES + 1];
	memset(big, 'b', NOTE_BYTES);
	big[NOTE_BYTES] = 0;
	put("100.txt", big);
	list = open_notes();
	CHECK(count == MAX_NOTES && is(100, "card five") && !there("5.txt"));
	CHECK(is(6, "p") && there("6.txt") && there("100.txt"));
	slot = 9;
	remove_done(list, true);
	fw89_screen_pop(list);
	list = open_notes();
	CHECK(count == MAX_NOTES && is(9, "card six") && !there("6.txt") && there("100.txt"));
	fw89_screen_pop(list);
}
/* A cut before each change: every note is in the list once afterwards, and the pin is on its own. */
static void test_take_over_cut(void) {
	static const char *const all[] = {"phone zero", "phone three", "card zero", "card one",
	        "card two", "card three", "card seven"};
	for (int at = 0; at < 14; at++) {
		both();
		fflush(stderr);
		pid_t child = fork();
		if (!child) {
			steps = at;
			take_over();
			_exit(at < 12 ? 1 : 0); /* five notes written and removed, and the pin */
		}
		int status = -1;
		CHECK(child > 0 && waitpid(child, &status, 0) == child && status == 0);
		fw89_screen *list = open_notes();
		CHECK(count == 7 && rmdir(card_dir) == 0);
		for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++)
			CHECK(listed(all[i]) == 1);
		CHECK(is((unsigned)phone_pin(), "card three") && is(0, "phone zero") && is(3, "phone three"));
		fw89_screen_pop(list);
	}
}

static uint16_t icon_of(fw89_screen *list, const char *title) {
	for (unsigned i = 0; i < count; i++)
		if (!strcmp(notes[i].title, title)) {
			struct fw89_row r = {0};
			row(list, i, &r);
			return r.icon;
		}
	return FW89_ICON_NONE;
}
static void test_pin(void) {
	fresh();
	fw89_screen *list = open_notes();
	write_note("zero");
	write_note("one");
	uint16_t plain = icon_of(list, "one");
	/* No idle widget shows it: the user is told where to choose it. */
	dialog_title = NULL;
	choose_note(list, "one", 2);
	CHECK(strstr(sheet_items, "extras.pin|") && phone_pin() == 1);
	CHECK(dialog_title && !strcmp(dialog_last.text, "extras.pin_hint"));
	CHECK(icon_of(list, "one") != plain && icon_of(list, "zero") == plain);
	/* One does: only the toast. */
	widget = FW89_IDLE_PINNED;
	dialog_title = NULL;
	choose_note(list, "zero", 2);
	CHECK(phone_pin() == 0 && !dialog_title && icon_of(list, "one") == plain);
	choose_note(list, "zero", 2);
	CHECK(strstr(sheet_items, "extras.unpin|") && phone_pin() == -1);
	CHECK(icon_of(list, "zero") == plain && count == 2);
	fw89_screen_pop(list);
}
/* The right softkey ends the search first, then it leaves. */
static void test_search_back(void) {
	const struct fw89_key back = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT};
	fw89_screen *list = open_notes();
	strcpy(query, "zer");
	fw89_screen_rebuild(list);
	CHECK(count == 1 && key(list, &back) && !*query && count == 2);
	CHECK(!key(list, &back));
	fw89_screen_pop(list);
}
/* With every number taken New says so, also while a search shows a part. */
static void test_full(void) {
	const struct fw89_key centre = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_CENTER};
	fresh();
	char file[128];
	for (unsigned id = 0; id < MAX_NOTES; id++) {
		CHECK(path(file, id) == 0);
		write_all(file, id ? "p" : "zero", id ? 1 : 4);
	}
	fw89_screen *list = open_notes();
	last_error[0] = 0;
	options(list, 0);
	CHECK(the_app.top == list && !strcmp(last_error, "tools.notes_full"));
	strcpy(query, "nothing");
	fw89_screen_rebuild(list);
	last_error[0] = 0;
	CHECK(!count && key(list, &centre) && the_app.top == list);
	CHECK(!strcmp(last_error, "tools.notes_full"));
	last_error[0] = 0;
	fw89_app_notes.open(&the_app, "sent");
	CHECK(the_app.top == list && !strcmp(last_error, "tools.notes_full"));
	fw89_screen_pop(list);
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	work = argv[1];
	snprintf(phone_dir, sizeof(phone_dir), "%s/phone", argv[1]);
	CHECK(snprintf(card_root, sizeof(card_root), "%s/card", argv[1]) < (int)sizeof(card_root));
	snprintf(card_dir, sizeof(card_dir), "%s/fw89var/apps/notes", card_root);
	char cmd[300];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	CHECK(system(cmd) == 0);
	const struct fw89_app_definition *app = &fw89_app_notes;
	/* Notes of firmware before SDK 1.1, one of them cut in its save, are in the list. */
	char old[300];
	snprintf(old, sizeof(old), "%s/notes.0.txt", work);
	write_all(old, "older", 5);
	snprintf(old, sizeof(old), "%s/notes.7.txt.tmp", work);
	write_all(old, "cut", 3);
	CHECK(app->create(&the_app) == 0 && count == 2 && is(0, "older"));
	CHECK(read_note(7, text, sizeof(text)) == 0 && !strcmp(text, "cut"));
	fw89_screen_pop(the_app.top);
	for (unsigned id = 0; id < 8; id += 7)
		CHECK(path(old, id) == 0 && unlink(old) == 0);
	CHECK(app->create(&the_app) == 0);

	/* OK on the empty list writes a note; a full memory is named, and the text stays. */
	CHECK(key(the_app.top, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_CENTER}));
	const char *why = NULL;
	full = true;
	CHECK(!save(the_app.top, "zero", &why, NULL) && !strcmp(why, "files.err_phone_full"));
	full = false;
	fw89_screen_pop(the_app.top);

	/* Two notes sent without saving the first: two files. */
	app->open(&the_app, "one");
	app->open(&the_app, "two");
	CHECK(editor_save("two") && editor_save("one"));
	CHECK(count == 2 && is(0, "two") && is(1, "one"));

	/* A note is edited while another is sent and saved. */
	activate(the_app.top, 1);
	sheet_chosen(the_app.top, 0);
	CHECK(!strcmp(editor_text, "one"));
	app->open(&the_app, "three");
	CHECK(editor_save("three"));
	CHECK(editor_save("one, edited"));
	CHECK(is(0, "two") && is(1, "one, edited") && is(2, "three"));

	/* The question about a note is open while another is sent: it still edits its own. */
	activate(the_app.top, 0);
	fw89_screen *list = the_app.top;
	app->open(&the_app, "four");
	CHECK(editor_save("four"));
	sheet_chosen(list, 0);
	CHECK(!strcmp(editor_text, "two"));
	CHECK(editor_save("two, edited"));
	CHECK(is(0, "two, edited") && is(3, "four"));

	/* A deleted note's file is taken again. */
	activate(list, 1);
	sheet_chosen(list, 1);
	dialog_done(list, true);
	CHECK(count == 3 && is(1, ""));
	app->open(&the_app, "five");
	CHECK(editor_save("five") && is(1, "five"));

	fw89_screen_pop(the_app.top);

	/* A power cut between the two last steps of a save leaves only the .tmp. */
	char file[128], tmp[140];
	CHECK(path(file, 1) == 0);
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);
	CHECK(rename(file, tmp) == 0 && taken(1));
	CHECK(app->create(&the_app) == 0);
	CHECK(count == 4 && !strcmp(notes[1].title, "five") && is(1, "five") && access(tmp, F_OK));
	/* An empty one is no note, and its slot is free again. */
	CHECK(rename(file, tmp) == 0 && truncate(tmp, 0) == 0);
	fw89_screen_rebuild(the_app.top);
	CHECK(count == 3 && !taken(1) && access(tmp, F_OK));
	/* Beside its note a .tmp is an older, unfinished save. */
	CHECK(path(file, 0) == 0);
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);
	write_all(tmp, "tw", 2);
	fw89_screen_rebuild(the_app.top);
	CHECK(count == 3 && is(0, "two, edited") && access(tmp, F_OK));
	fw89_screen_pop(the_app.top);

	test_cut();
	test_take_over();
	test_take_over_cut();
	test_pin();
	test_search_back();
	test_full();

	printf("test_notes: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
