/* SPDX-License-Identifier: MIT */
/*
 * The folder's picture grid in Files (apps/files/grid.c, included) while its worker reads a file:
 * leaving the folder doesn't wait for the read, opening a video waits until the worker's memory is
 * free, and the worker ends and frees what it held either way.
 *
 *   test_files_grid WORKDIR
 */
#include <fw89/system/picture.h>
#include <fw89/system/video.h>
#include "sdk_stand_in_files.h"

#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include "../../../apps/files/files.h"

static struct files app_files;
static uint16_t shown[4];

struct fw89_surface *fw89_surface_create(int w, int h) {
	static struct fw89_surface s;
	static uint16_t px[240 * 240];
	s = (struct fw89_surface){.pixels = px, .width = w, .height = h, .stride = w};
	return &s;
}
void fw89_surface_destroy(struct fw89_surface *s) {
	(void)s;
}
void fw89_surface_fill_rectangle(struct fw89_surface *s, int x, int y, int w, int h, uint16_t c) {
	for (int i = 0; i < h; i++)
		for (int j = 0; j < w; j++)
			s->pixels[(y + i) * s->stride + x + j] = c;
}
void fw89_surface_draw_line(struct fw89_surface *s, int x0, int y0, int x1, int y1, uint16_t c) {
	(void)s, (void)x0, (void)y0, (void)x1, (void)y1, (void)c;
}
uint16_t fw89_theme_color(enum fw89_color color) {
	(void)color;
	return 0;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s, (void)pill;
}
void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	(void)s;
	*w = 240;
	*h = 240;
}
fw89_element fw89_panel_add_text(fw89_screen *s, fw89_element parent, uint32_t flags,
        enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s, (void)flags, (void)style, (void)color, (void)text;
	return parent;
}
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s, (void)el, (void)text;
}
void fw89_element_redraw_image_part(
        fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	(void)s, (void)el, (void)x, (void)y, (void)w, (void)h;
}
int fw89_path_join(const char *base, const char *rel, char *dst, size_t cap) {
	return snprintf(dst, cap, "%s/%s", base, rel) < (int)cap ? 0 : -ENAMETOOLONG;
}
enum fw89_file_kind fw89_file_get_kind(const char *name) {
	return strstr(name, ".jpg") ? FW89_FILE_PICTURE : FW89_FILE_OTHER;
}
struct files *files_of(fw89_screen *s) {
	(void)s;
	return &app_files;
}
unsigned files_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void files_sort(struct files_folder *d) {
	(void)d;
}

int fw89_video_open(const char *path, uint32_t flags, fw89_video **out) {
	(void)path, (void)flags, (void)out;
	return -EINVAL;
}
void fw89_video_view(fw89_video *v, int box_w, int box_h, int turn, int *w, int *h) {
	(void)v, (void)box_w, (void)box_h, (void)turn;
	*w = *h = 0;
}
int fw89_video_play(fw89_video *v) {
	(void)v;
	return -EINVAL;
}
bool fw89_video_frame(fw89_video *v, uint16_t *px, int stride, uint32_t *seq) {
	(void)v, (void)px, (void)stride, (void)seq;
	return false;
}
enum fw89_video_state fw89_video_get_state(fw89_video *v) {
	(void)v;
	return FW89_VIDEO_FAILED;
}
void fw89_video_close(fw89_video *v) {
	(void)v;
}

/* Opens wait while stuck is set, as in a slow read. */
static atomic_bool stuck, cancelled;
static atomic_int reading, opened;
int fw89_picture_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	static struct fw89_picture p = {.pixels = shown, .width = 2, .height = 2};
	(void)path;
	*out = NULL;
	atomic_fetch_add(&opened, 1);
	atomic_fetch_add(&reading, 1);
	while (atomic_load(&stuck))
		usleep(1000);
	atomic_store(&cancelled, !o->progress(0, o->context));
	atomic_fetch_sub(&reading, 1);
	if (atomic_load(&cancelled))
		return -ECANCELED;
	*out = &p;
	return 0;
}
void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}

#include "../../../apps/files/grid.c"

static void build(fw89_screen *s) {
	(void)s;
}
static const struct fw89_screen_definition screen = {.id = "folder", .build = build};
static struct files_entry entries[] = {{.name = "a.jpg"}, {.name = "b.jpg"}};
static struct files_folder folder;

static void wait_for(atomic_int *n, int value) {
	for (int i = 0; i < 5000 && atomic_load(n) != value; i++) {
		usleep(1000);
		fire_timers();
	}
	CHECK(atomic_load(n) == value);
}

/* Ends the read after ms, so that a wait for it shows as time and not as a hang. */
static void *release(void *ms) {
	usleep(*(int *)ms * 1000);
	atomic_store(&stuck, false);
	return NULL;
}

int main(int argc, char **argv) {
	(void)argv;
	if (argc != 2)
		return 2;
	pthread_t t;
	folder = (struct files_folder){.path = "card", .e = entries, .n = 2};
	folder.screen = fw89_screen_push(&the_app, &screen, &folder);
	app_files.front = folder.screen;

	/* A page that loads. */
	CHECK(files_grid(folder.screen));
	wait_for(&opened, 2);
	for (int i = 0; i < 5000 && folder.grid->busy; i++) {
		usleep(1000);
		fire_timers();
	}
	CHECK(!folder.grid->busy && folder.grid->tiles[1].pixels && folder.grid->tiles[1].w == 2);
	files_grid_stop(&folder);
	CHECK(!folder.grid);

	/* The folder is left: nothing waits for the read, which goes on for 2 s. */
	int ms = 2000;
	atomic_store(&stuck, true);
	CHECK(files_grid(folder.screen));
	wait_for(&reading, 1);
	CHECK(pthread_create(&t, NULL, release, &ms) == 0);
	app_files.front = NULL;
	files_grid_stop(&folder);
	CHECK(atomic_load(&stuck) && !folder.grid);
	pthread_join(t, NULL);
	wait_for(&reading, 0);
	CHECK(atomic_load(&cancelled));

	/* A video opens from the folder: the worker has ended before. */
	ms = 50;
	atomic_store(&stuck, true);
	app_files.front = folder.screen;
	CHECK(files_grid(folder.screen));
	wait_for(&reading, 1);
	CHECK(pthread_create(&t, NULL, release, &ms) == 0);
	files_grid_stop(&folder);
	CHECK(!atomic_load(&reading) && atomic_load(&cancelled) && !folder.grid);
	pthread_join(t, NULL);
	usleep(20000); /* the first worker's last put, for the leak check */
	fw89_screen_pop(folder.screen);
	return failures ? 1 : 0;
}
