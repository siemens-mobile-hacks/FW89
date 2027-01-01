/* SPDX-License-Identifier: MIT */
/*
 * The Pictures app (apps/pictures/pictures.c) with the phone's own decoders on a screen of W x H,
 * for pictures_view.py: opens FILE and does STEPS, one letter each, then prints what the viewer
 * holds. The view's pixels go to OUT-1.raw, OUT-2.raw, ... (RGB565).
 *
 *   f full screen on or off   r a quarter turn    n, p the next, the previous picture
 *   z, x zoom in, out         . until every decode has ended   F until an animation shows
 *   s save the view, printing "view W H copy W H decodes N kept N/BYTES"
 *
 *   pictures_view W H STEPS OUT FILE
 */
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include "sdk_stand_in_actions.h"

#include <time.h>

static bool progress_shown;

void fw89_progress_dialog_close(fw89_screen *s) {
	(void)s;
}
void fw89_progress_dialog_show(fw89_screen *s, uint16_t icon, const char *title,
        void (*cancelled_fn)(fw89_screen *s)) {
	(void)s;
	(void)icon;
	(void)title;
	(void)cancelled_fn;
	progress_shown = true;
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

static unsigned opened;
static int count_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	int ret = fw89_picture_open(path, o, out);
	if (ret == 0 && !(o->mode & FW89_PICTURE_MODE_PREVIEW))
		__atomic_add_fetch(&opened, 1, __ATOMIC_SEQ_CST);
	return ret;
}
#define fw89_picture_open count_open
#include "pictures.c"

static void settle(struct viewer *v) {
	for (int i = 0; i < 20000 && (v->job || v->sharp || v->prefetch || v->lister); i++) {
		fire_timers();
		nanosleep(&(struct timespec){0, 1000000}, NULL);
	}
	CHECK(!v->job && !v->sharp && !v->prefetch && !v->lister);
}

static void save(const struct viewer *v, const char *out, unsigned n) {
	char path[600];
	unsigned kept = 0;
	for (unsigned i = 0; i < CACHE_N; i++)
		kept += v->cache[i].c.px != NULL;
	snprintf(path, sizeof(path), "%s-%u.raw", out, n);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(v->view, 2, (size_t)v->vw * v->vh, f) == (size_t)v->vw * v->vh);
	if (f)
		fclose(f);
	printf("view %d %d copy %u %u decodes %u kept %u/%u\n", v->vw, v->vh, (unsigned)v->fit.w,
	        (unsigned)v->fit.h, __atomic_load_n(&opened, __ATOMIC_SEQ_CST), kept,
	        (unsigned)cache_bytes(v));
}

int main(int argc, char **argv) {
	if (argc != 6)
		return 2;
	stand_in_w = atoi(argv[1]);
	stand_in_h = atoi(argv[2]);
	CHECK(fw89_app_pictures.create(&the_app) == 0);
	struct viewer *v = the_app.data;
	fw89_app_pictures.open(&the_app, argv[5]);
	unsigned saved = 0;
	for (const char *s = argv[3]; *s; s++)
		switch (*s) {
			case 'f':
				toggle_full(v);
				break;
			case 'r':
				rotate(v);
				break;
			case 'n':
			case 'p':
				step(v, *s == 'n' ? 1 : -1);
				break;
			case 'z':
			case 'x':
				zoom_by(v, *s == 'z' ? 1 : -1);
				break;
			case '.':
				settle(v);
				break;
			case 'F':
				for (int i = 0; i < 5000 && !v->fit.px; i++) {
					fire_timers();
					nanosleep(&(struct timespec){0, 1000000}, NULL);
				}
				CHECK(v->fit.px && animated(v));
				break;
			case 's':
				save(v, argv[4], ++saved);
				break;
			default:
				return 2;
		}
	CHECK(!progress_shown);
	while (the_app.top)
		fw89_screen_pop(the_app.top);
	fw89_app_pictures.destroy(&the_app);
	nanosleep(&(struct timespec){0, 100000000}, NULL); /* the detached threads end */
	return failures ? 1 : 0;
}
