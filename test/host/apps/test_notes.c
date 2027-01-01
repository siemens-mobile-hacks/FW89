/* SPDX-License-Identifier: MIT */
/*
 * Notes (apps/notes/notes.c) with more than one editor open: Calculator sends notes while another
 * is edited, and each is saved in its own file.
 *
 *   test_notes WORKDIR
 */
#include "sdk_stand_in_edit.h"

#undef FW89_FOLDER_APPS
#define FW89_FOLDER_APPS work
static bool full; /* /data refuses the next save */
static int replace(const char *path, const void *data, size_t len) {
	return full ? -ENOSPC : fw89_file_replace(path, data, len);
}
#define fw89_file_replace replace
#include "notes.c"

static bool is(unsigned id, const char *want) {
	char file[128], got[NOTE_BYTES + 1] = "";
	CHECK(path(file, id) == 0);
	read_all(file, got, NOTE_BYTES);
	return !strcmp(got, want);
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	work = argv[1];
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

	printf("test_notes: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
