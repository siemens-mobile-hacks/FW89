/* SPDX-License-Identifier: MIT */
/*
 * The folder picker (ui/sdk/folder_pick.c): New folder refuses a name that is too long instead of
 * cutting it, and the picture picker shows folders and pictures only.
 *
 *   test_folder_name WORKDIR
 */
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include "sdk_stand_in_edit.h"

#include "../../../ui/sdk/folder_pick.c"

enum fw89_file_kind fw89_file_get_kind(const char *name) {
	return strstr(name, ".jpg") ? FW89_FILE_PICTURE : FW89_FILE_OTHER;
}

static uint8_t card = FW89_CARD_MOUNTED;
void fw89_status_get(struct fw89_status *out) {
	*out = (struct fw89_status){.card = card};
}
int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	(void)mask;
	(void)fn;
	(void)ctx;
	return 1;
}
void fw89_event_unsubscribe(int id) {
	(void)id;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned focus) {
	(void)s;
	(void)focus;
}
void fw89_list_set_path_line(fw89_screen *s, const char *path) {
	(void)s;
	(void)path;
}
int fw89_name_compare(const char *a, const char *b) {
	return strcmp(a, b);
}
bool fw89_name_equals(const char *a, const char *b) {
	return !strcmp(a, b);
}

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	(void)avail;
	(void)total;
	(void)unit;
	return false;
}
void ui_free_text(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%llu", (unsigned long long)bytes);
}
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	(void)def;
	*out = NULL;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
int fw89_settings_get_string(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	(void)st;
	(void)id;
	(void)len;
	*buf = '\0';
	return 0;
}
int fw89_settings_set_string(fw89_settings *st, uint16_t id, const char *value) {
	(void)st;
	(void)id;
	(void)value;
	return 0;
}

static bool done(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)path;
	(void)ctx;
	return true;
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	work = argv[1];
	char cmd[700], text[400] = "";
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	CHECK(system(cmd) == 0);

	fw89_screen *s = fw89_screen_push(&the_app, &pick_def, calloc(1, sizeof(struct pick)));
	struct pick *p = pick_of(s);
	p->done = done;
	snprintf(p->at, sizeof(p->at), "%s", work);
	new_folder(s);
	const char *why = NULL;
	for (int i = 0; i < 130; i++)
		strcat(text, "Ж");
	CHECK(!editor_done(the_app.top, text, &why, NULL) && why && !strcmp(why, "files.name_long"));
	snprintf(cmd, sizeof(cmd), "test -z \"$(ls '%s')\"", work);
	CHECK(system(cmd) == 0);

	/* The spaces around a name don't count. */
	CHECK(editor_done(the_app.top, "   Photos   ", &why, NULL));
	snprintf(cmd, sizeof(cmd), "test -d '%s/Photos'", work);
	CHECK(system(cmd) == 0);
	/* On a card that went meanwhile. */
	card = FW89_CARD_NONE;
	strcpy(p->at, FW89_FOLDER_CARD);
	CHECK(!editor_done(the_app.top, "Photos", &why, NULL) && !strcmp(why, "files.err_removed"));
	card = FW89_CARD_MOUNTED;
	while (the_app.top)
		fw89_screen_pop(the_app.top);

	snprintf(cmd, sizeof(cmd), "cd '%s' && touch a.jpg b.txt c.mp3", work);
	CHECK(system(cmd) == 0);
	const struct fw89_folder_picker def = {.title = "", .chosen = done};
	static const struct {
		fw89_screen *(*push)(fw89_app *app, const struct fw89_folder_picker *def, void *ctx);
		unsigned items;
	} kinds[] = {{fw89_folder_picker_push, 1}, {fw89_file_pick, 4}, {fw89_picture_pick, 2}};
	for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) {
		s = kinds[i].push(&the_app, &def, NULL);
		p = pick_of(s);
		snprintf(p->at, sizeof(p->at), "%s", work);
		load_items(p);
		CHECK(p->nitems == kinds[i].items && !strcmp(p->items[0].name, "Photos"));
		CHECK(!i || !strcmp(p->items[1].name, "a.jpg"));
		fw89_screen_pop(s);
	}
	return failures != 0;
}
