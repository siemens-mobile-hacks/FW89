/* SPDX-License-Identifier: MIT */
/*
 * What Gallery (apps/gallery/gallery.c, included) shows without a picture; what it gives Pictures:
 * the album, in its order; that the UI never waits for the worker while that reads a file; that it
 * finds what changed while another app was in front, without reading a file when nothing did; that
 * it has the folder the Camera saves in; and that a deleted picture leaves it.
 *
 *   test_gallery_app WORKDIR
 */
#include <fw89/system/bus.h>
#include <fw89/system/picture.h>
#include <fw89/system/fs.h>
#include "sdk_stand_in_actions.h"

#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static struct fw89_surface area = {.width = 240, .height = 240, .stride = 240};
static struct fw89_status status;
static fw89_event_callback on_ev;
static char camera_saves[64]; /* the Camera's setting */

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
static atomic_int reading, read_all;
int fw89_picture_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	(void)path;
	*out = NULL;
	atomic_fetch_add(&reading, 1);
	atomic_fetch_add(&read_all, 1);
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
int fw89_settings_open(const struct fw89_settings_definition *d, fw89_settings **out) {
	CHECK(!strcmp(d->name, "camera") && d->count == 1 && !strcmp(d->settings->name, "location"));
	*out = (fw89_settings *)camera_saves;
	return 0;
}
int fw89_settings_get_string(fw89_settings *st, uint16_t id, char *buf, size_t len) {
	CHECK(id == 7); /* KEY_LOCATION of apps/camera/prefs.c */
	return snprintf(buf, len, "%s", (const char *)st);
}
void fw89_settings_close(fw89_settings *st) {
	(void)st;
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

/* Another app was in front. */
static void back(void) {
	fw89_app_gallery.resume(&the_app);
	CHECK(!the_app.top->empty); /* the album stays while it looks */
	scanned();
}

static const char *focused(void) {
	return fw89_path_file_name(g->shown.items[g->at].path);
}

static void press(enum fw89_key_role role) {
	key(the_app.top, &(struct fw89_key){.type = FW89_KEY_PRESS, .role = role});
}

static void test_changes(void) {
	CHECK(system("rm -rf data card && mkdir -p data/Pictures/trip card P &&"
	             "touch -d 2020-01-02 data/Pictures/a.jpg; touch -d 2020-01-03 data/Pictures/b.jpg;"
	             "touch -d 2020-01-01 data/Pictures/trip/c.jpg") == 0);
	choose(the_app.top, ALL);
	scanned();
	press(FW89_KEY_ROLE_RIGHT);
	CHECK(g->shown.count == 3 && !strcmp(focused(), "a.jpg"));

	int before = atomic_load(&read_all);
	back();
	CHECK(atomic_load(&read_all) == before && !strcmp(focused(), "a.jpg"));

	/* A new photo, and one deleted in Files. */
	CHECK(system("touch -d 2020-01-04 data/Pictures/n.jpg") == 0);
	back();
	CHECK(g->shown.count == 4 && g->at == 2 && !strcmp(focused(), "a.jpg"));
	unlink("data/Pictures/trip/c.jpg");
	unlink("data/Pictures/a.jpg");
	back();
	CHECK(g->shown.count == 2 && g->at == 1 && !strcmp(focused(), "b.jpg"));

	/* To another page while it looks: that page comes first, and then the look. */
	CHECK(system("for i in 1 2 3 4 5 6 7 8 9; do touch -d 2019-01-0$i data/Pictures/$i.jpg; done") == 0);
	back();
	CHECK(g->shown.count == 11 && g->at == 1);
	unlink("data/Pictures/9.jpg");
	fw89_app_gallery.resume(&the_app);
	press(FW89_KEY_ROLE_UP);
	scanned();
	CHECK(g->shown.count == 10 && g->at == 9 && g->page == 9 && !strcmp(focused(), "1.jpg"));
}

/* The folder chosen in the Camera; also one that holds Pictures. */
static void test_camera_folder(void) {
	CHECK(system("rm -rf data && mkdir -p data/Pictures data/Screenshots &&"
	             "touch P/p.jpg data/Pictures/a.jpg data/Screenshots/s.jpg") == 0);
	strcpy(camera_saves, "P");
	choose(the_app.top, ALL);
	scanned();
	CHECK(g->shown.count == 3);
	choose(the_app.top, PHOTOS);
	scanned();
	CHECK(g->shown.count == 2);
	choose(the_app.top, SHOTS);
	scanned();
	CHECK(g->shown.count == 1);
	strcpy(camera_saves, "data");
	choose(the_app.top, ALL);
	scanned();
	CHECK(g->shown.count == 2);
	camera_saves[0] = 0;
	unlink("P/p.jpg");
}

static void ask_delete(const char *name) {
	press(FW89_KEY_ROLE_SOFT_LEFT);
	pick(the_app.top, "files.delete");
	CHECK(!strcmp(asked_about, name));
}

static void test_options(void) {
	CHECK(system("rm -rf data && mkdir -p data/Pictures && cd data/Pictures &&"
	             "touch -d 2020-01-03 c.jpg; touch -d 2020-01-02 b.jpg; touch -d 2020-01-01 a.jpg") == 0);
	choose(the_app.top, ALL);
	scanned();
	press(FW89_KEY_ROLE_RIGHT);
	press(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strcmp(sheet_items, "gallery.all|gallery.photos|gallery.shots|gallery.refresh|"
	                           "files.send_bt|files.show|files.delete|"));
	pick(the_app.top, "files.show");
	CHECK(!strcmp(started, "files data/Pictures/b.jpg"));
	pick(the_app.top, "files.send_bt");
	CHECK(!strcmp(started, "files send:data/Pictures/b.jpg"));

	ask_delete("b.jpg");
	answer(the_app.top, false);
	scanned();
	CHECK(g->shown.count == 3 && !access("data/Pictures/b.jpg", F_OK));
	/* The one asked about, though the focus has moved. */
	ask_delete("b.jpg");
	press(FW89_KEY_ROLE_RIGHT);
	answer(the_app.top, true);
	scanned();
	CHECK(access("data/Pictures/b.jpg", F_OK) && g->shown.count == 2 && !strcmp(focused(), "a.jpg"));
	int before = atomic_load(&read_all);
	back();
	CHECK(atomic_load(&read_all) == before); /* it knew */

	/* While a file is being read. */
	ask_delete("a.jpg");
	atomic_store(&stuck, true);
	load_page();
	pthread_t t = get_stuck();
	answer(the_app.top, true);
	unstick(t);
	scanned();
	CHECK(g->shown.count == 1 && !strcmp(focused(), "c.jpg"));
	ask_delete("c.jpg");
	answer(the_app.top, true);
	scanned();
	CHECK(the_app.top->empty && !strcmp(empty_line, "gallery.empty"));
	press(FW89_KEY_ROLE_SOFT_LEFT);
	CHECK(!strstr(sheet_items, "files."));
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
	CHECK(the_app.top->empty && !strcmp(empty_line, "gallery.empty"));
	CHECK(!strcmp(empty_hint, "shot.hint"));
	card(FW89_CARD_MOUNTED);
	CHECK(the_app.top->empty && !strcmp(empty_line, "gallery.empty"));

	/* The phone's own pictures need no card. */
	CHECK(system("touch data/Pictures/a.jpg") == 0);
	card(FW89_CARD_MOUNTED);
	card(FW89_CARD_NONE);
	CHECK(!the_app.top->empty && g->shown.count == 1);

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
	CHECK(!the_app.top->empty && g->shown.count == 1);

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
	CHECK(g->shown.count == 4);

	test_changes();
	test_camera_folder();
	test_options();
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_gallery.destroy(&the_app);
	usleep(20000); /* the worker's last put */
	return failures ? 1 : 0;
}
