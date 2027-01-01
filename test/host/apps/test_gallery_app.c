/* SPDX-License-Identifier: MIT */
/*
 * What Gallery (apps/gallery/gallery.c, included) shows without a picture: that no card is in, or
 * that there is none; what it gives Pictures: the album, in its order; and that the UI never waits
 * for the worker while that reads a file.
 *
 *   test_gallery_app WORKDIR
 */
#include <fw89/system/bus.h>
#include <fw89/system/picture.h>
#include <fw89/system/fs.h>
#include "sdk_stand_in_files.h"

#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static struct fw89_surface area = {.width = 240, .height = 240, .stride = 240};
static struct fw89_status status;
static fw89_event_callback on_ev;
static char started[256];

struct fw89_surface *fw89_surface_create(int w, int h) {
	(void)w;
	(void)h;
	return &area;
}
void fw89_surface_destroy(struct fw89_surface *s) {
	(void)s;
}
void fw89_surface_fill_rectangle(struct fw89_surface *s, int x, int y, int w, int h, uint16_t color) {
	(void)s;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
	(void)color;
}
void fw89_surface_draw_line(struct fw89_surface *s, int x0, int y0, int x1, int y1, uint16_t color) {
	fw89_surface_fill_rectangle(s, x0, y0, x1, y1, color);
}
uint16_t fw89_theme_color(enum fw89_color color) {
	return (uint16_t)color;
}
bool fw89_picture_name(const char *name) {
	return strstr(name, ".jpg") != NULL;
}
/* A read that takes as long as the test wants: opens wait while stuck is set. */
static atomic_bool stuck, cancelled;
static atomic_int reading;
int fw89_picture_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	(void)path;
	*out = NULL;
	atomic_fetch_add(&reading, 1);
	while (atomic_load(&stuck))
		usleep(1000);
	atomic_store(&cancelled, !o->progress(0, o->context));
	atomic_fetch_sub(&reading, 1);
	return -EINVAL;
}
void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}
int fw89_path_join(const char *base, const char *rel, char *dst, size_t cap) {
	return snprintf(dst, cap, "%s/%s", base, rel) < (int)cap ? 0 : -ENAMETOOLONG;
}
bool fw89_path_is_within(const char *path, const char *dir) {
	return !strncmp(path, dir, strlen(dir));
}
void fw89_screenshot_get_chosen_folder(char *buf, size_t len) {
	snprintf(buf, len, "%s", "");
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s;
	(void)pill;
}
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	(void)s;
	*w = *h = 240;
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
int fw89_app_start(const char *id, const char *arg) {
	snprintf(started, sizeof(started), "%s %s", id, arg);
	return 0;
}
void fw89_status_get(struct fw89_status *out) {
	*out = status;
}
int fw89_event_subscribe(fw89_app *a, unsigned mask, fw89_event_callback fn, void *ctx) {
	(void)a;
	(void)mask;
	(void)ctx;
	on_ev = fn;
	return 0;
}

#undef FW89_FOLDER_CARD
#undef FW89_FOLDER_PHONE
#define FW89_FOLDER_CARD "card"
#define FW89_FOLDER_PHONE "data"
#include "../../../apps/gallery/gallery.c"

static void scanned(void) {
	for (int i = 0; i < 5000 && g->busy; i++) {
		usleep(1000);
		fire_timers();
	}
	CHECK(!g->busy);
}

/* A worker in a read, and something that ends the read should the UI wait for it. */
static atomic_bool waited, over;
static void *rescue(void *arg) {
	for (int i = 0; i < 2000 && !atomic_load(&over); i++)
		usleep(1000);
	if (!atomic_load(&over))
		atomic_store(&waited, true);
	atomic_store(&stuck, false);
	return arg;
}
static pthread_t get_stuck(void) {
	pthread_t t;
	atomic_store(&stuck, true);
	atomic_store(&waited, false);
	atomic_store(&over, false);
	for (int i = 0; i < 5000 && !atomic_load(&reading); i++) {
		usleep(1000);
		fire_timers();
	}
	CHECK(atomic_load(&reading) == 1);
	CHECK(pthread_create(&t, NULL, rescue, NULL) == 0);
	return t;
}
static void unstick(pthread_t t) {
	CHECK(!atomic_load(&waited));
	atomic_store(&over, true);
	pthread_join(t, NULL);
	for (int i = 0; i < 5000 && atomic_load(&reading); i++)
		usleep(1000);
	CHECK(atomic_load(&cancelled));
}

static void card(uint8_t state) {
	struct fw89_event ev = {.type = FW89_EVENT_CARD};
	status.card = ev.data.card.state = state;
	on_ev(&ev, NULL);
	scanned();
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	mkdir(argv[1], 0755);
	if (chdir(argv[1]) != 0 || system("rm -rf card data && mkdir -p card data/Pictures") != 0)
		return 2;
	status.card = FW89_CARD_NONE;
	CHECK(fw89_app_gallery.create(&the_app) == 0);
	scanned();
	CHECK(the_app.top->empty && !strcmp(empty_line, "files.no_card"));
	card(FW89_CARD_MOUNTED);
	CHECK(the_app.top->empty && !strcmp(empty_line, "gallery.empty"));
	card(FW89_CARD_NONE);
	CHECK(the_app.top->empty && !strcmp(empty_line, "files.no_card"));

	/* The phone's own pictures need no card. */
	CHECK(system("touch data/Pictures/a.jpg") == 0);
	card(FW89_CARD_MOUNTED);
	card(FW89_CARD_NONE);
	CHECK(!the_app.top->empty && g->count == 1);

	/* The newest first, whatever their names. */
	CHECK(system("touch -d 2020-01-02 data/Pictures/a.jpg; touch -d 2020-01-03 data/Pictures/b.jpg;"
	             "touch -d 2020-01-01 data/Pictures/c.jpg") == 0);
	card(FW89_CARD_MOUNTED);
	struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_RIGHT};
	struct fw89_key centre = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_CENTER};
	key(the_app.top, &right);
	key(the_app.top, &centre);
	CHECK(!strcmp(started, "pictures list:1\ndata/Pictures/b.jpg\ndata/Pictures/a.jpg\n"
	                       "data/Pictures/c.jpg"));

	/* Another album, then out of Gallery, while a file is being read. */
	CHECK(system("mkdir data/Screenshots && touch data/Screenshots/s.jpg") == 0);
	atomic_store(&stuck, true);
	choose(the_app.top, ALL);
	pthread_t t = get_stuck();
	choose(the_app.top, SHOTS);
	CHECK(the_app.top->empty && !strcmp(empty_line, "gallery.scan"));
	unstick(t);
	scanned();
	CHECK(!the_app.top->empty && g->count == 1);

	atomic_store(&stuck, true);
	choose(the_app.top, ALL);
	t = get_stuck();
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_gallery.destroy(&the_app);
	CHECK(!g);
	/* Opened again before that worker has ended. */
	CHECK(fw89_app_gallery.create(&the_app) == 0);
	fire_timers();
	unstick(t);
	scanned();
	CHECK(g->count == 4);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_gallery.destroy(&the_app);
	usleep(20000); /* the worker's last put */
	return failures ? 1 : 0;
}
