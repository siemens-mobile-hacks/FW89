/* SPDX-License-Identifier: MIT */
/*
 * The viewer (apps/viewer/viewer.c) while the card with its file goes and comes back: the file is
 * closed meanwhile, opens again at the same place, and one that changed or is gone says so. And
 * another file that comes while the text of the one before is in the editor.
 *
 *   test_viewer_app WORKDIR
 */
#include <fw89/system/ui.h>
#include "sdk_stand_in_files.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *card_dir;
static char toast[64], shown[64], hint[64];
static fw89_event_callback card_event;
static void *card_ctx;

int fw89_event_subscribe(fw89_app *app, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)app;
	CHECK(mask == FW89_EVENT_CARD);
	card_event = fn;
	card_ctx = ctx;
	return 1;
}
bool fw89_path_is_within(const char *path, const char *dir) {
	size_t n = strlen(dir);
	return !strncmp(path, dir, n) && (!path[n] || path[n] == '/');
}
static void note_toast(const char *text, uint16_t icon) {
	(void)icon;
	snprintf(toast, sizeof(toast), "%s", text);
}
static void note_empty(fw89_screen *s, uint16_t icon, const char *line, const char *more) {
	fw89_screen_set_empty_message(s, icon, line, more);
	snprintf(shown, sizeof(shown), "%s", line);
	snprintf(hint, sizeof(hint), "%s", more ? more : "");
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	(void)s;
	*w = 200;
	*h = 200;
}
int fw89_text_line_height(enum fw89_text_style style) {
	(void)style;
	return 20;
}
int fw89_text_part_width(enum fw89_text_style style, const char *text, size_t len) {
	(void)style;
	(void)text;
	(void)len;
	return 8;
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
static bool (*editor_done)(fw89_screen *s, const char *text, const char **why, void *context);
static char typing[2048]; /* in the editor in front */
static void nothing(fw89_screen *s) {
	(void)s;
}
static const struct fw89_screen_definition editor_def = {.id = "editor", .build = nothing};
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	editor_done = def->done;
	snprintf(typing, sizeof(typing), "%s", def->text ? def->text : "");
	return fw89_screen_push(app, &editor_def, ctx);
}
int fw89_editor_get_text(fw89_screen *s, char *buf, size_t len) {
	CHECK(s == the_app.top && s->def == &editor_def);
	if (strlen(typing) >= len)
		return -ENOSPC;
	strcpy(buf, typing);
	return 0;
}
fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_definition *def, void *ctx) {
	return fw89_editor_push(app, def, ctx);
}
static bool at_start;
void fw89_editor_go_to_start(fw89_screen *s) {
	CHECK(s == the_app.top);
	at_start = true;
}
static uint8_t card_state = FW89_CARD_MOUNTED;
const char *fw89_card_missing(bool named, const char **hint) {
	CHECK(!named);
	if (hint)
		*hint = "hint";
	return card_state == FW89_CARD_MOUNTED ? NULL : card_state == FW89_CARD_FAILED ? "unreadable" : "missing";
}
/* Without one there is no file of the app's own: nothing is kept between two files. */
static const char *own_dir, *large_dir;
int fw89_app_path_of(const char *id, const char *name, char *out, size_t cap) {
	(void)id;
	return own_dir && snprintf(out, cap, "%s/%s", own_dir, name) < (int)cap ? 0 : -ENOENT;
}
int fw89_app_large_path_of(const char *id, const char *name, char *out, size_t cap) {
	(void)id;
	return large_dir && snprintf(out, cap, "%s/%s", large_dir, name) < (int)cap ? 0 : -ENOENT;
}
int fw89_file_open_read(const char *path) {
	char ready[520];
	snprintf(ready, sizeof(ready), "%s.~fw", path);
	if (access(path, F_OK))
		rename(ready, path);
	int fd = open(path, O_RDONLY);
	return fd < 0 ? -errno : fd;
}
struct fw89_file_update {
	char path[512];
	FILE *f;
};
int fw89_file_update_begin(const char *path, fw89_file_update **out) {
	char ready[520];
	*out = calloc(1, sizeof(**out));
	snprintf((*out)->path, sizeof((*out)->path), "%s", path);
	snprintf(ready, sizeof(ready), "%s.~fw", path);
	(*out)->f = fopen(ready, "wb");
	CHECK((*out)->f);
	return 0;
}
int fw89_file_update_write(fw89_file_update *u, const void *data, size_t len) {
	return fwrite(data, 1, len, u->f) == len ? 0 : -EIO;
}
static int end_update(fw89_file_update *u, bool keep) {
	char ready[520];
	snprintf(ready, sizeof(ready), "%s.~fw", u->path);
	int err = fclose(u->f) || (keep ? rename(ready, u->path) : unlink(ready)) ? -EIO : 0;
	free(u);
	return err;
}
static int commit_error;
int fw89_file_update_commit(fw89_file_update *u) {
	int err = end_update(u, !commit_error);
	return commit_error ? commit_error : err;
}
void fw89_file_update_cancel(fw89_file_update *u) {
	end_update(u, false);
}
int fw89_file_replace(const char *path, const void *data, size_t len) {
	fw89_file_update *u;
	int err = fw89_file_update_begin(path, &u);
	if (!err)
		err = fw89_file_update_write(u, data, len);
	return err ? err : fw89_file_update_commit(u);
}
static bool progress;
void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	(void)cancelled;
	progress = true;
}
void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	(void)s;
	(void)item;
	(void)counts;
	(void)bytes;
	CHECK(progress && percent < 100);
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
	progress = false;
}
int fw89_settings_open(const struct fw89_settings_definition *def, fw89_settings **out) {
	(void)def;
	*out = NULL;
	return *out ? 0 : -1;
}
void fw89_settings_close(fw89_settings *s) {
	(void)s;
}
int fw89_settings_get_bool(fw89_settings *s, uint16_t id, bool *out) {
	(void)s;
	(void)id;
	*out = true;
	return 0;
}
int fw89_settings_set_bool(fw89_settings *s, uint16_t id, bool on) {
	(void)s;
	(void)id;
	(void)on;
	return 0;
}

#define fw89_toast_show note_toast
#define fw89_screen_set_empty_message note_empty
#undef FW89_FOLDER_CARD
#define FW89_FOLDER_CARD card_dir
#include "../../../apps/viewer/viewer.c"

static const struct fw89_app_definition *app = &fw89_app_viewer;
static struct viewer *v;

static void card(int state) {
	struct fw89_event ev = {.type = FW89_EVENT_CARD};
	card_state = (uint8_t)state;
	ev.data.card.state = state;
	card_event(&ev, card_ctx);
}

static void write_lines(const char *path, unsigned lines, time_t when) {
	FILE *f = fopen(path, "w");
	CHECK(f);
	for (unsigned i = 0; f && i < lines; i++)
		fprintf(f, "line %u\n", i);
	if (f)
		fclose(f);
	struct timespec t[2] = {{.tv_sec = when}, {.tv_sec = when}};
	CHECK(utimensat(AT_FDCWD, path, t, 0) == 0);
}

static bool holds(const char *path, const char *want) {
	char got[2048] = "";
	FILE *f = fopen(path, "rb");
	CHECK(f);
	if (f) {
		got[fread(got, 1, sizeof(got) - 1, f)] = 0;
		fclose(f);
	}
	return !strcmp(got, want);
}
static void write_text(const char *path, const char *text) {
	FILE *f = fopen(path, "wb");
	CHECK(f && fputs(text, f) >= 0 && !fclose(f));
}
static bool editing(const char *path) {
	return the_app.top->def == &editor_def && v->field == the_app.top && !strcmp(v->path, path);
}
static bool viewing(const char *path) {
	return the_app.top == v->s && !v->field && !v->next && !strcmp(v->path, path);
}
/* Opens path over the editor, whose changed text is asked about. */
static void open_over(const char *path) {
	sheet_title[0] = last_error[0] = 0;
	app->open(&the_app, path);
	CHECK(!strcmp(sheet_title, "files.tag_save") && the_app.top->def == &editor_def);
}
static void edit_text(const char *path, const char *text) {
	char arg[310];
	snprintf(arg, sizeof(arg), "edit:%s", path);
	app->open(&the_app, arg);
	for (unsigned i = 0; i < 100 && progress; i++)
		fire_timers();
	CHECK(editing(path));
	snprintf(typing, sizeof(typing), "%s", text);
}

/* Files opens another file while one is edited. */
static void test_next_file(const char *dir) {
	char a[300], b[300], arg[310], large[300], undo[310];
	own_dir = dir;
	snprintf(large, sizeof(large), "%s/large", dir);
	mkdir(large, 0777);
	large_dir = large;
	snprintf(a, sizeof(a), "%s/next-a.txt", dir);
	snprintf(b, sizeof(b), "%s/next-b.txt", dir);
	snprintf(arg, sizeof(arg), "edit:%s", b);
	write_text(a, "first");
	write_text(b, "second");
	CHECK(app->create(&the_app) == 0);
	v = the_app.data;

	/* Nothing typed: the editor closes, without a question. */
	edit_text(a, "first");
	app->open(&the_app, arg);
	CHECK(!sheet_title[0] && editing(b) && !strcmp(typing, "second"));
	app->open(&the_app, a);
	CHECK(!sheet_title[0] && viewing(a));

	/* Stay: the text goes on in its editor and is saved in its file. */
	options(v);
	CHECK(!strstr(sheet_items, "extras.undo") && strstr(sheet_items, "|tools.edit|viewer.go_offset|"));
	at_start = false;
	edit_text(a, "first, longer");
	CHECK(at_start);
	open_over(arg);
	CHECK(!strcmp(sheet_items, "files.save|contacts.discard_ok|"));
	sheet_chosen(the_app.top, -1);
	CHECK(editing(a) && !v->next && !strcmp(typing, "first, longer"));
	const char *why = NULL;
	CHECK(editor_done(the_app.top, typing, &why, NULL));
	fw89_screen_pop(the_app.top);
	CHECK(viewing(a) && holds(a, "first, longer") && holds(b, "second"));
	/* What the save replaced is a large file of the app's, until it is undone. */
	snprintf(undo, sizeof(undo), "%s/undo0", large);
	CHECK(holds(undo, "first"));
	options(v);
	CHECK(strstr(sheet_items, "|tools.edit|extras.undo|viewer.go_offset|ui.no_wrap|"));
	sheet_chosen(the_app.top, 9);
	CHECK(viewing(a) && holds(a, "first") && access(undo, F_OK));

	/* Save, then the other file, to edit or to read. */
	edit_text(a, "saved");
	open_over(arg);
	sheet_chosen(the_app.top, 0);
	CHECK(editing(b) && !strcmp(typing, "second") && holds(a, "saved") && holds(b, "second"));
	strcpy(typing, "second, saved");
	open_over(a);
	sheet_chosen(the_app.top, 0);
	CHECK(viewing(a) && holds(a, "saved") && holds(b, "second, saved"));

	/* Discard. */
	edit_text(a, "dropped");
	open_over(b);
	sheet_chosen(the_app.top, 1);
	CHECK(viewing(b) && holds(a, "saved") && holds(b, "second, saved"));

	/* It can't be saved, as the file changed meanwhile: the text stays until it is dropped. */
	edit_text(a, "mine");
	write_text(a, "another's");
	open_over(b);
	sheet_chosen(the_app.top, 0);
	CHECK(!strcmp(last_error, "extras.cant_save") && editing(a) && !v->next && !strcmp(typing, "mine"));
	CHECK(holds(a, "another's"));
	open_over(b);
	sheet_chosen(the_app.top, 1);
	CHECK(viewing(b) && holds(a, "another's"));

	/* No room: that is said, and the text stays. */
	edit_text(a, "mine");
	open_over(b);
	commit_error = -ENOSPC;
	sheet_chosen(the_app.top, 0);
	commit_error = 0;
	CHECK(!strcmp(last_error, "files.err_phone_full") && editing(a) && holds(a, "another's"));
	open_over(b);
	sheet_chosen(the_app.top, 1);

	/* A large file is saved in steps. */
	char start[32];
	write_lines(a, 3000, 1000);
	edit_text(a, "line X\n");
	open_over(b);
	sheet_chosen(the_app.top, 0);
	CHECK(progress && v->next);
	/* Something else in front stops it: both stay. */
	app->pause(&the_app);
	CHECK(!progress && editing(a) && !v->next);
	app->resume(&the_app);
	open_over(b);
	sheet_chosen(the_app.top, 0);
	for (unsigned i = 0; i < 100 && progress; i++)
		fire_timers();
	CHECK(viewing(b) && holds(b, "second, saved"));
	FILE *f = fopen(a, "rb");
	CHECK(f && fgets(start, sizeof(start), f) && !strcmp(start, "line X\n"));
	if (f)
		fclose(f);

	/* Closed while it asks. */
	edit_text(b, "gone with the app");
	open_over(a);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	app->destroy(&the_app);
	CHECK(holds(b, "second, saved"));
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	char dir[256], text[300], other[300];
	snprintf(dir, sizeof(dir), "%s/card", argv[1]);
	snprintf(text, sizeof(text), "%s/a.txt", dir);
	snprintf(other, sizeof(other), "%s/b.txt", argv[1]);
	mkdir(argv[1], 0755);
	mkdir(dir, 0755);
	card_dir = dir;
	write_lines(text, 100, 1000);
	write_lines(other, 100, 1000);

	CHECK(app->create(&the_app) == 0);
	v = the_app.data;
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_RIGHT};

	/* In the background, as text and as hex: closed, and open again at the same place. */
	for (int hex = 0; hex < 2; hex++) {
		char arg[310];
		snprintf(arg, sizeof(arg), "%s:%s", hex ? "hex" : "text", text);
		app->open(&the_app, arg);
		CHECK(view_key(v->s, &right) && view_key(v->s, &right));
		uint64_t top = v->top;
		CHECK(top > 0 && v->fd >= 0);
		app->pause(&the_app);
		card(FW89_CARD_NONE);
		CHECK(v->fd < 0 && !strcmp(shown, "missing") && !strcmp(hint, "hint"));
		CHECK(!view_key(v->s, &right));
		card(FW89_CARD_NONE);
		shown[0] = 0;
		card(FW89_CARD_MOUNTED);
		app->resume(&the_app);
		fire_timers();
		CHECK(v->fd >= 0 && !v->err && v->top == top && v->hex == hex && !shown[0] && !toast[0]);
	}

	/* Changed meanwhile: from its start, and said once the viewer is in front. */
	app->pause(&the_app);
	card(FW89_CARD_NONE);
	write_lines(text, 100, 2000);
	card(FW89_CARD_MOUNTED);
	CHECK(v->fd >= 0 && v->top == 0 && v->hex && !toast[0]);
	app->resume(&the_app);
	fire_timers();
	CHECK(!strcmp(toast, "viewer.changed"));
	toast[0] = 0;

	/* In front: at once. Another file opened before that is said: not about that one. */
	card(FW89_CARD_NONE);
	write_lines(text, 50, 2000);
	card(FW89_CARD_MOUNTED);
	CHECK(!strcmp(toast, "viewer.changed"));
	toast[0] = 0;
	app->pause(&the_app);
	card(FW89_CARD_NONE);
	write_lines(text, 60, 2000);
	card(FW89_CARD_MOUNTED);
	app->resume(&the_app);
	app->open(&the_app, other);
	fire_timers();
	CHECK(!toast[0]);

	/* A replacement that a power cut interrupted is finished; such a file itself opens too. */
	char left[310];
	snprintf(left, sizeof(left), "%s.~fw", other);
	CHECK(rename(other, left) == 0);
	app->open(&the_app, left);
	CHECK(!v->err && v->fd >= 0);
	app->open(&the_app, other);
	CHECK(!v->err && v->fd >= 0 && access(left, F_OK));

	/* A file elsewhere stays open. */
	int fd = v->fd;
	card(FW89_CARD_NONE);
	CHECK(fd >= 0 && v->fd == fd);
	card(FW89_CARD_MOUNTED);
	CHECK(v->fd == fd);

	/* While Edit reads through a large file: it stops and lets the file go. */
	write_lines(text, 5000, 2000);
	app->open(&the_app, text);
	CHECK(begin_edit(v) && v->edit->timer && v->edit->source >= 0 && progress);
	fire_timers();
	CHECK(v->edit->at > 0 && v->edit->at < v->size);
	card(FW89_CARD_NONE);
	CHECK(!v->edit->timer && v->edit->source < 0 && !progress && v->fd < 0);
	CHECK(!begin_edit(v));
	card(FW89_CARD_MOUNTED);
	CHECK(v->fd >= 0 && !toast[0]);

	/* Gone meanwhile. */
	app->open(&the_app, text);
	card(FW89_CARD_NONE);
	CHECK(unlink(text) == 0);
	card(FW89_CARD_MOUNTED);
	CHECK(v->fd < 0 && !strcmp(shown, "viewer.cant_open") && !strcmp(hint, "files.err_gone"));
	CHECK(!toast[0]);

	fw89_screen_pop(the_app.top);
	app->destroy(&the_app);
	test_next_file(argv[1]);
	printf("test_viewer_app: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
