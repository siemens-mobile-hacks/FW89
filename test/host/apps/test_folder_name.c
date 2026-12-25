/* SPDX-License-Identifier: MIT */
/*
 * The folder picker's New folder (ui/sdk/folder_pick.c): a name that is too long is refused, not
 * cut.
 *
 *   test_folder_name WORKDIR
 */
#include "sdk_stand_in_edit.h"

#include "../../../ui/sdk/folder_pick.c"

int fw89_file_kind(const char *name) {
	(void)name;
	return FW89_FILE_OTHER;
}

void fw89_status_get(struct fw89_status *out) {
	*out = (struct fw89_status){.card = FW89_CARD_MOUNTED};
}
int fw89_subscribe(fw89_app *app, unsigned mask, fw89_event_fn fn, void *ctx) {
	(void)app;
	(void)mask;
	(void)fn;
	(void)ctx;
	return 1;
}
void fw89_unsubscribe(int id) {
	(void)id;
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focus(fw89_screen *s, unsigned focus) {
	(void)s;
	(void)focus;
}
void fw89_list_path(fw89_screen *s, const char *path) {
	(void)s;
	(void)path;
}
int fw89_collate(const char *a, const char *b) {
	return strcmp(a, b);
}
bool fw89_same_name(const char *a, const char *b) {
	return !strcmp(a, b);
}

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	(void)avail;
	(void)total;
	(void)unit;
	return false;
}
void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%llu", (unsigned long long)bytes);
}
fw89_settings *fw89_settings_open(const struct fw89_settings_def *def) {
	(void)def;
	return NULL;
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
}
size_t fw89_settings_get_str(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	(void)st;
	(void)id;
	(void)len;
	*buf = '\0';
	return 0;
}
int fw89_settings_set_str(fw89_settings *st, uint16_t id, const char *value) {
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
	CHECK(!editor_done(the_app.top, text, &why) && why && !strcmp(why, "files.name_long"));
	snprintf(cmd, sizeof(cmd), "test -z \"$(ls '%s')\"", work);
	CHECK(system(cmd) == 0);

	/* The spaces around a name don't count. */
	CHECK(editor_done(the_app.top, "   Photos   ", &why));
	snprintf(cmd, sizeof(cmd), "test -d '%s/Photos'", work);
	CHECK(system(cmd) == 0);
	return failures != 0;
}
