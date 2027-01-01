/* SPDX-License-Identifier: MIT */
/*
 * The Pictures app (apps/pictures/pictures.c) on the host, its decoder a stand-in that gives the
 * file's first byte as every pixel: a file replaced under the same name is decoded again, whether
 * its copy was kept, decoded ahead, or in front. In the background it has no file open, an
 * animation's neither, and a picture that is gone after it shows the error. A turn while zoomed
 * keeps the middle of the view. Gallery's list is kept in its order. A picture deleted gives way
 * to the next, the last one to nothing; a broken one has only the options that work. A file that starts with 'G' is an animation, 'L' a large picture.
 *
 *   test_pictures_app WORKDIR
 */
#include <fw89/system/picture.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include "sdk_stand_in_actions.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pictures.c"

static atomic_uint decodes, open_now;

static int first_byte(const char *path) {
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	int c = fgetc(f);
	fclose(f);
	return c;
}

bool fw89_picture_name(const char *name) {
	const char *dot = strrchr(name, '.');
	return dot && !strcmp(dot, ".png");
}
int fw89_picture_get_info(const char *path, struct fw89_picture_info *info) {
	int c = first_byte(path);
	*info = (struct fw89_picture_info){.format = FW89_PICTURE_PNG, .frame_count = 1, .width = 4, .height = 4};
	if (c == 'G') {
		info->animated = true;
		info->frame_count = 2;
	} else if (c == 'L') {
		info->width = 1200;
		info->height = 2000;
	}
	return c < 0 ? -ENOENT : 0;
}
int fw89_picture_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	(void)o;
	int c = first_byte(path);
	if (c < 0)
		return -ENOENT;
	struct fw89_picture *p = calloc(1, sizeof(*p));
	if (!p || !(p->pixels = malloc(16 * sizeof(*p->pixels))))
		abort();
	fw89_picture_get_info(path, &p->info);
	p->width = p->height = 4;
	for (unsigned i = 0; i < 16; i++)
		p->pixels[i] = (uint16_t)c;
	atomic_fetch_add(&decodes, 1);
	atomic_fetch_add(&open_now, 1);
	*out = p;
	return 0;
}
int fw89_picture_load_next_frame(struct fw89_picture *p) {
	p->pixels[0]++;
	return p->info.frame_count > 1 ? 0 : -ENOENT;
}
void fw89_picture_close(struct fw89_picture *p) {
	free(p->pixels);
	free(p);
	atomic_fetch_sub(&open_now, 1);
}
const char *fw89_picture_format_name(enum fw89_picture_format format) {
	(void)format;
	return "PNG";
}
void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
}
void fw89_progress_dialog_show(fw89_screen *s, uint16_t icon, const char *title,
        void (*cancelled_fn)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	(void)cancelled_fn;
}
void fw89_progress_update(fw89_screen *s, const char *item, const char *counts, unsigned percent,
        const char *bytes) {
	(void)s;
	(void)item;
	(void)counts;
	(void)percent;
	(void)bytes;
}
int fw89_local_time_from_unix(uint32_t when, struct fw89_date_time *t) {
	(void)when;
	*t = (struct fw89_date_time){.year = 1970, .month = 1, .day = 1};
	return 0;
}
int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	(void)id;
	*value = 0;
	return 0;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
int fw89_wallpaper_set(const char *path) {
	(void)path;
	return 0;
}

static char dir[200];

static const char *file(const char *name) {
	static char path[4][300];
	static unsigned i;
	char *p = path[i++ % 4];
	snprintf(p, sizeof(path[0]), "%s/%s", dir, name);
	return p;
}

/* mtime in seconds: a new file has a time or a size of its own. */
static void write_file(const char *name, const char *text, time_t mtime) {
	FILE *f = fopen(file(name), "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
	struct timespec t[2] = {{mtime, 0}, {mtime, 0}};
	CHECK(utimensat(AT_FDCWD, file(name), t, 0) == 0);
}

/* The pixel shown once every decode has ended. */
static int shown(void) {
	struct viewer *v = the_app.data;
	for (int i = 0; i < 5000 && (v->job || v->sharp || v->prefetch || v->lister); i++) {
		fire_timers();
		nanosleep(&(struct timespec){0, 1000000}, NULL);
	}
	CHECK(!v->job && !v->prefetch && !v->lister);
	return v->fit.px ? v->fit.px[0] : -1;
}

static int open_at(const char *name) {
	fw89_app_pictures.open(&the_app, file(name));
	return shown();
}

static bool closed(void) {
	for (int i = 0; i < 2000 && atomic_load(&open_now); i++)
		nanosleep(&(struct timespec){0, 1000000}, NULL);
	return !atomic_load(&open_now);
}

/* Until the viewer shows a frame of the animation other than px. */
static bool moves(int px) {
	struct viewer *v = the_app.data;
	for (int i = 0; i < 2000; i++) {
		fire_timers();
		if (v->fit.px && v->fit.px[0] != px)
			return true;
		nanosleep(&(struct timespec){0, 1000000}, NULL);
	}
	return false;
}

static void test_background(void) {
	struct viewer *v = the_app.data;
	write_file("g.png", "G", 1000);
	fw89_app_pictures.open(&the_app, file("g.png"));
	CHECK(moves(-1) && moves(v->fit.px[0]));
	CHECK(atomic_load(&open_now) == 1);
	fw89_app_pictures.pause(&the_app);
	CHECK(closed());
	fire_timers();
	CHECK(v->fit.px && !v->err); /* its last frame stays for the switcher */
	int px = v->fit.px[0];
	fw89_app_pictures.resume(&the_app);
	CHECK(moves(px) && !v->err);

	/* Another file under its name, then none, as after a PC had the card. */
	fw89_app_pictures.pause(&the_app);
	write_file("g.png", "a", 2000);
	fw89_app_pictures.resume(&the_app);
	CHECK(shown() == 'a' && !animated(v));
	write_file("g.png", "G", 3000);
	CHECK(open_at("a.png") == 'x');
	fw89_app_pictures.open(&the_app, file("g.png"));
	CHECK(moves(-1));
	fw89_app_pictures.pause(&the_app);
	unlink(file("g.png"));
	fw89_app_pictures.resume(&the_app);
	CHECK(shown() == -1 && v->err == -ENOENT && the_app.top->empty);

	/* A still that was open stays as it is. */
	CHECK(open_at("a.png") == 'x');
	unsigned before = atomic_load(&decodes);
	fw89_app_pictures.pause(&the_app);
	fw89_app_pictures.resume(&the_app);
	CHECK(shown() == 'x' && atomic_load(&decodes) == before);
}

/* The picture's own pixel in the middle of the view. */
static void middle(const struct viewer *v, int *x, int *y) {
	struct rect r = view_rect(v);
	*x = (int)(r.x + r.w / 2);
	*y = (int)(r.y + r.h / 2);
}

static void test_turn(void) {
	struct viewer *v = the_app.data;
	int x0, y0, x, y;
	write_file("l.png", "L", 1000);
	CHECK(open_at("l.png") == 'L');
	zoom_toggle(v);
	CHECK(zoomed(v));
	int cy = v->cy;
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_UP}));
	CHECK(v->cy < cy);
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_REPEAT, .role = FW89_KEY_ROLE_DOWN}));
	CHECK(v->cy == cy);
	pan(v, 2, 0);
	pan(v, 0, -3);
	middle(v, &x0, &y0);
	for (int i = 0; i < 4; i++) {
		rotate(v);
		middle(v, &x, &y);
		CHECK(abs(x - x0) <= 2 && abs(y - y0) <= 2);
	}
	CHECK(shown() == 'L');
}

static void test_list(void) {
	struct viewer *v = the_app.data;
	char arg[1200];
	write_file("a.png", "a", 1000);
	write_file("b.png", "b", 1000);
	write_file("c.png", "c", 1000);
	int n = snprintf(arg, sizeof(arg), "list:1\n%s", file("b.png"));
	n += snprintf(arg + n, sizeof(arg) - (size_t)n, "\n%s", file("c.png"));
	snprintf(arg + n, sizeof(arg) - (size_t)n, "\n%s", file("a.png"));
	fw89_app_pictures.open(&the_app, arg);
	CHECK(shown() == 'c' && v->n == 3 && v->at == 1 && !strcmp(v->path, file("c.png")));
	step(v, 1);
	CHECK(shown() == 'a' && v->at == 2);
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_DOWN}));
	CHECK(shown() == 'b' && v->at == 0);
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_REPEAT, .role = FW89_KEY_ROLE_DOWN}));
	CHECK(v->at == 0);
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_UP}));
	CHECK(shown() == 'a' && v->at == 2);
	fw89_app_pictures.open(&the_app, "list:3\n/a\n/b");
	CHECK(!strcmp(last_error, "gallery.open_failed"));
	/* Files' again: the folder by name. */
	CHECK(open_at("b.png") == 'b');
	for (int i = 0; i < 2000 && v->lister; i++) {
		fire_timers();
		nanosleep(&(struct timespec){0, 1000000}, NULL);
	}
	CHECK(v->n == 4 && v->at == 1); /* with l.png */
	unlink(file("c.png"));
}

static void ask_delete(void) {
	struct viewer *v = the_app.data;
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT}));
	pick(v->s, "files.delete");
	CHECK(!strcmp(asked_about, fw89_path_file_name(v->path)));
}

static void test_options(void) {
	struct viewer *v = the_app.data;
	char arg[1200];
	write_file("g.png", "G", 1000);
	int n = snprintf(arg, sizeof(arg), "list:1\n%s", file("b.png"));
	n += snprintf(arg + n, sizeof(arg) - (size_t)n, "\n%s", file("g.png"));
	snprintf(arg + n, sizeof(arg) - (size_t)n, "\n%s", file("a.png"));
	fw89_app_pictures.open(&the_app, arg);
	CHECK(moves(-1));
	ask_delete();
	CHECK(strstr(sheet_items, "pictures.wallpaper|files.send_bt|files.show|files.delete|"));
	answer(v->s, false);
	CHECK(!access(file("g.png"), F_OK));
	ask_delete();
	answer(v->s, true); /* an animation, so its file was open */
	CHECK(access(file("g.png"), F_OK) && shown() == 'a' && v->n == 2 && v->at == 1);
	ask_delete();
	answer(v->s, true);
	CHECK(shown() == 'b' && v->n == 1 && v->at == 0);

	unlink(file("b.png"));
	fw89_app_pictures.open(&the_app, arg);
	CHECK(shown() == -1 && v->err);
	CHECK(view_key(v->s, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_LEFT}));
	CHECK(!strcmp(sheet_items, "pictures.info|files.send_bt|files.show|files.delete|"));

	write_file("b.png", "b", 1000);
	snprintf(arg, sizeof(arg), "list:0\n%s", file("b.png"));
	fw89_app_pictures.open(&the_app, arg);
	CHECK(shown() == 'b');
	ask_delete();
	answer(v->s, true);
	CHECK(!the_app.top && !v->s);
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	mkdir(dir, 0755);
	/* An earlier run's. */
	unlink(file("g.png"));
	unlink(file("l.png"));
	unlink(file("c.png"));
	write_file("a.png", "a", 1000);
	write_file("b.png", "b", 1000);

	CHECK(fw89_app_pictures.create(&the_app) == 0);
	CHECK(open_at("a.png") == 'a');
	CHECK(atomic_load(&decodes) == 2); /* b was decoded ahead */
	step(the_app.data, 1);
	CHECK(shown() == 'b');
	step(the_app.data, 1);
	CHECK(shown() == 'a');
	CHECK(atomic_load(&decodes) == 2); /* files left alone aren't decoded again */

	write_file("a.png", "A", 2000); /* in front, another time */
	CHECK(open_at("a.png") == 'A');
	write_file("b.png", "BB", 1000); /* kept, another size */
	step(the_app.data, 1);
	CHECK(shown() == 'B');
	write_file("a.png", "x", 3000); /* kept, and opened from Files */
	CHECK(open_at("a.png") == 'x');
	test_background();
	test_turn();
	test_list();
	test_options();

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_pictures.destroy(&the_app);
	/* The decode threads are detached: let them end before the leak check. */
	nanosleep(&(struct timespec){0, 100000000}, NULL);
	return failures ? 1 : 0;
}
