/* SPDX-License-Identifier: MIT */
/*
 * The Pictures app (apps/pictures/pictures.c) on the host, its decoder a stand-in that gives the
 * file's first byte as every pixel: a file replaced under the same name is decoded again, whether
 * its copy was kept, decoded ahead, or in front.
 *
 *   test_pictures_app WORKDIR
 */
#include "sdk_stand_in_files.h"

#include <fcntl.h>
#include <sys/stat.h>

#include "pictures.c"

static atomic_uint decodes;

bool fw89_picture_name(const char *name) {
	const char *dot = strrchr(name, '.');
	return dot && !strcmp(dot, ".png");
}
int fw89_picture_probe(const char *path, struct fw89_picture_info *info) {
	(void)path;
	*info = (struct fw89_picture_info){.format = FW89_PICTURE_PNG, .frames = 1, .w = 4, .h = 4};
	return 0;
}
int fw89_picture_open(
        const char *path, const struct fw89_picture_opts *o, struct fw89_picture **out) {
	(void)o;
	FILE *f = fopen(path, "r");
	if (!f)
		return -ENOENT;
	int c = fgetc(f);
	fclose(f);
	struct fw89_picture *p = calloc(1, sizeof(*p));
	if (!p || !(p->px = malloc(16 * sizeof(*p->px))))
		abort();
	fw89_picture_probe(path, &p->info);
	p->w = p->h = 4;
	for (unsigned i = 0; i < 16; i++)
		p->px[i] = (uint16_t)c;
	atomic_fetch_add(&decodes, 1);
	*out = p;
	return 0;
}
int fw89_picture_next(struct fw89_picture *p) {
	(void)p;
	return -ENOENT;
}
void fw89_picture_close(struct fw89_picture *p) {
	free(p->px);
	free(p);
}
const char *fw89_picture_format_name(int format) {
	(void)format;
	return "PNG";
}
void fw89_progress_close(fw89_screen *s) {
	(void)s;
}
void fw89_progress_show(fw89_screen *s, uint16_t icon, const char *title,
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
int fw89_sys_get(int id, int32_t *value) {
	(void)id;
	*value = 0;
	return 0;
}
void fw89_title_pill(fw89_screen *s, const char *pill) {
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

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	mkdir(dir, 0755);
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

	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_pictures.destroy(&the_app);
	/* The decode threads are detached: let them end before the leak check. */
	nanosleep(&(struct timespec){0, 100000000}, NULL);
	return failures ? 1 : 0;
}
