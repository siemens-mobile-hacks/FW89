/* SPDX-License-Identifier: MIT */
/*
 * The viewer (apps/viewer/viewer.c) while the card with its file goes and comes back: the file is
 * closed meanwhile, opens again at the same place, and one that changed or is gone says so.
 *
 *   test_viewer_app WORKDIR
 */
#include "sdk_stand_in_files.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *card_dir;
static char toast[64], shown[64], hint[64];
static fw89_event_fn card_event;
static void *card_ctx;

int fw89_subscribe(fw89_app *app, unsigned mask, fw89_event_fn fn, void *ctx) {
	(void)app;
	CHECK(mask == FW89_EV_MASK(FW89_EV_CARD));
	card_event = fn;
	card_ctx = ctx;
	return 1;
}
bool fw89_path_within(const char *path, const char *dir) {
	size_t n = strlen(dir);
	return !strncmp(path, dir, n) && (!path[n] || path[n] == '/');
}
static void note_toast(const char *text, uint16_t icon) {
	(void)icon;
	snprintf(toast, sizeof(toast), "%s", text);
}
static void note_empty(fw89_screen *s, uint16_t icon, const char *line, const char *more) {
	fw89_empty(s, icon, line, more);
	snprintf(shown, sizeof(shown), "%s", line);
	snprintf(hint, sizeof(hint), "%s", more ? more : "");
}
void fw89_title_pill(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
void fw89_panel_area(fw89_screen *s, int *w, int *h) {
	(void)s;
	*w = 200;
	*h = 200;
}
int fw89_text_line(int style) {
	(void)style;
	return 20;
}
int fw89_text_width(int style, const char *text, size_t len) {
	(void)style;
	(void)text;
	(void)len;
	return 8;
}
fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}
void fw89_el_set_text(fw89_screen *s, fw89_el el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	(void)app;
	(void)def;
	(void)ctx;
	return NULL;
}
fw89_screen *fw89_prose_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	return fw89_editor_push(app, def, ctx);
}
/* No file of the app's own: nothing is kept between two files. */
int fw89_fs_app_path(const char *id, const char *name, char *out, size_t cap) {
	(void)id;
	(void)name;
	(void)out;
	(void)cap;
	return -ENOENT;
}
int fw89_fs_open(const char *path, bool (*valid)(const char *tmp, void *ctx), void *ctx) {
	(void)path;
	(void)valid;
	(void)ctx;
	return -ENOENT;
}
/* Nothing is saved here (test/host/ui/ports.py does). */
fw89_file_update *fw89_fs_begin(const char *path) {
	(void)path;
	errno = EROFS;
	return NULL;
}
int fw89_fs_write(fw89_file_update *u, const void *data, size_t len) {
	(void)u;
	(void)data;
	(void)len;
	return -EROFS;
}
int fw89_fs_commit(fw89_file_update *u) {
	(void)u;
	return -EROFS;
}
void fw89_fs_abort(fw89_file_update *u) {
	(void)u;
}
static bool progress;
void fw89_progress_show(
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
void fw89_progress_close(fw89_screen *s) {
	(void)s;
	progress = false;
}
fw89_settings *fw89_settings_open(const struct fw89_settings_def *def) {
	(void)def;
	return NULL;
}
void fw89_settings_close(fw89_settings *s) {
	(void)s;
}
bool fw89_settings_get_bool(fw89_settings *s, uint16_t id) {
	(void)s;
	(void)id;
	return true;
}
int fw89_settings_set_bool(fw89_settings *s, uint16_t id, bool on) {
	(void)s;
	(void)id;
	(void)on;
	return 0;
}

#define fw89_toast note_toast
#define fw89_empty note_empty
#undef FW89_DIR_CARD
#define FW89_DIR_CARD card_dir
#include "../../../apps/viewer/viewer.c"

static const struct fw89_app_def *app = &fw89_app_viewer;
static struct viewer *v;

static void card(int state) {
	struct fw89_event ev = {.type = FW89_EV_CARD};
	ev.u.card.state = state;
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
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_ROLE_RIGHT};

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
		CHECK(v->fd < 0 && !strcmp(shown, "files.no_card"));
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
	printf("test_viewer_app: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
