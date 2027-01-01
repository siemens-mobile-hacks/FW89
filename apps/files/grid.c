/* SPDX-License-Identifier: MIT */
/* The worker owns a snapshot. It never reads a live directory listing or draws on the UI. What it
 * works on is freed by whoever is last, the folder or the worker: a read can take long. */
#include <fw89/system/video.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "files.h"

#define PAGE 9
struct tile {
	char path[FOP_PATH_MAX];
	int w, h, turn, kind;
	uint16_t *pixels;
};
struct metadata {
	char *name;
	time_t modified;
	off_t size;
	bool known;
};
struct grid {
	struct files_folder *folder;
	struct fw89_surface *surface;
	fw89_element image, caption;
	struct tile tiles[PAGE];
	unsigned base, shown;
	int cell_w, cell_h; /* of the narrowest column */
	bool busy, valid;
	pthread_t thread;
	atomic_int refs, timer;
	atomic_uint ready;
	atomic_bool cancel, done;
	struct metadata *meta;
	unsigned count;
	char directory[FOP_PATH_MAX];
};
static bool progress(unsigned value, void *ctx) {
	(void)value;
	struct grid *g = ctx;
	return !atomic_load(&g->cancel);
}
static void video(struct grid *g, struct tile *t, int box_w, int box_h) {
	fw89_video *v = NULL;
	if (fw89_video_open(t->path, FW89_VIDEO_SILENT_PREVIEW, &v))
		return;
	fw89_video_view(v, box_w, box_h, 0, &t->w, &t->h);
	if (t->w > 0 && t->w <= box_w && t->h > 0 && t->h <= box_h && !fw89_video_play(v)) {
		uint16_t *pixels = malloc(t->w * t->h * 2);
		uint32_t seq = 0;
		for (int i = 0; pixels && i < 100 && !atomic_load(&g->cancel); i++) {
			if (fw89_video_frame(v, pixels, t->w, &seq)) {
				t->pixels = pixels;
				pixels = NULL;
				break;
			}
			if (fw89_video_get_state(v) != FW89_VIDEO_PLAYING)
				break;
			usleep(15000);
		}
		free(pixels);
	}
	fw89_video_close(v);
}
static void picture(struct grid *g, struct tile *t, int box_w, int box_h) {
	struct fw89_picture_options o = {.max_width = box_w,
	        .max_height = box_h,
	        .background_rgb = 0xffffff,
	        .progress = progress,
	        .context = g,
	        .mode = FW89_PICTURE_MODE_THUMBNAIL};
	struct fw89_picture *p = NULL;
	if (fw89_picture_open(t->path, &o, &p))
		return;
	size_t bytes = p->width * p->height * 2;
	t->w = p->width;
	t->h = p->height;
	t->turn = p->info.quarter_turns & 3;
	t->pixels = malloc(bytes);
	if (t->pixels)
		memcpy(t->pixels, p->pixels, bytes);
	fw89_picture_close(p);
}
static void clear(struct grid *g) {
	for (unsigned i = 0; i < PAGE; i++)
		free(g->tiles[i].pixels);
	memset(g->tiles, 0, sizeof(g->tiles));
	if (g->meta)
		for (unsigned i = 0; i < g->count; i++)
			free(g->meta[i].name);
	free(g->meta);
	g->meta = NULL;
	g->valid = false;
	g->shown = 0;
}
static void put(struct grid *g) {
	if (atomic_fetch_sub(&g->refs, 1) == 1) {
		clear(g);
		free(g);
	}
}
static void *worker(void *ctx) {
	struct grid *g = ctx;
	if (g->meta) {
		for (unsigned i = 0; i < g->count && !atomic_load(&g->cancel); i++) {
			struct metadata *m = g->meta + i;
			char path[FOP_PATH_MAX];
			struct stat st;
			if (m->name && !fw89_path_join(g->directory, m->name, path, sizeof(path)) &&
			        !stat(path, &st)) {
				m->known = true;
				m->size = st.st_size;
				m->modified = st.st_mtime;
			}
		}
	} else
		for (unsigned i = 0; i < PAGE && !atomic_load(&g->cancel); i++) {
			struct tile *t = &g->tiles[i];
			if (t->kind == FW89_FILE_VIDEO)
				video(g, t, g->cell_w - 6, g->cell_h - 6);
			if (t->kind == FW89_FILE_PICTURE)
				picture(g, t, g->cell_w - 6, g->cell_h - 6);
			atomic_store(&g->ready, i + 1);
			fw89_app_post(g->timer);
		}
	atomic_store(&g->done, true);
	fw89_app_post(g->timer);
	put(g);
	return NULL;
}
static void tick(void *ctx) {
	struct grid *g = ctx;
	struct files_folder *d = g->folder;
	if (!atomic_load(&g->done)) {
		unsigned n = atomic_load(&g->ready);
		if (!atomic_load(&g->cancel) && g->shown != n) {
			g->shown = n;
			fw89_screen_rebuild(d->screen);
		}
		return;
	}
	pthread_join(g->thread, NULL);
	fw89_timer_stop(g->timer);
	g->timer = 0;
	g->busy = false;
	if (atomic_load(&g->cancel))
		clear(g);
	else if (g->meta) {
		unsigned focus = files_focus(d->screen);
		if (focus < d->n)
			snprintf(d->focus_name, 256, "%s", d->e[focus].name);
		for (unsigned i = 0; i < g->count; i++)
			if (g->meta[i].name) {
				struct files_entry *e = d->e + i;
				e->sized = true;
				e->unknown = !g->meta[i].known;
				e->size = g->meta[i].size;
				e->modified = g->meta[i].modified;
			}
		files_sort(d);
		d->sorted = true;
		clear(g);
	} else
		g->shown = PAGE;
	fw89_screen_rebuild(d->screen);
}
static void start(struct grid *g) {
	atomic_store(&g->cancel, false);
	atomic_store(&g->done, false);
	atomic_store(&g->ready, 0);
	g->timer = fw89_app_listen(fw89_screen_app(g->folder->screen), tick, g);
	if (g->timer <= 0) {
		clear(g);
		return;
	}
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 64 * 1024);
	struct sched_param sp = {.sched_priority = 80};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	atomic_fetch_add(&g->refs, 1);
	int err = pthread_create(&g->thread, &attr, worker, g);
	if (err == EPERM) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&g->thread, &attr, worker, g);
	}
	pthread_attr_destroy(&attr);
	g->busy = !err;
	if (err) {
		atomic_fetch_sub(&g->refs, 1);
		fw89_timer_stop(g->timer);
		g->timer = 0;
		clear(g);
	}
}
void files_grid_cancel(struct files_folder *d) {
	struct grid *g = d->grid;
	if (!g)
		return;
	if (g->busy)
		atomic_store(&g->cancel, true);
	else
		clear(g);
}
void files_grid_stop(struct files_folder *d) {
	struct grid *g = d->grid;
	if (!g)
		return;
	if (g->busy) {
		struct files *f = d->screen ? files_of(d->screen) : NULL;
		atomic_store(&g->cancel, true);
		/* While the folder stays in front a video is about to open, which needs the memory. */
		if (f && f->front == d->screen)
			pthread_join(g->thread, NULL);
		else
			pthread_detach(g->thread);
		fw89_timer_stop(g->timer);
		g->timer = 0;
	}
	fw89_surface_destroy(g->surface);
	put(g);
	d->grid = NULL;
}
static struct grid *get(struct files_folder *d) {
	if (!d->grid) {
		d->grid = calloc(1, sizeof(*d->grid));
		if (d->grid)
			d->grid->refs = 1;
	}
	if (d->grid)
		d->grid->folder = d;
	return d->grid;
}
void files_metadata(struct files_folder *d) {
	if (d->sorted || d->panel->sort < SIZE)
		return;
	struct grid *g = get(d);
	if (!g || g->busy)
		return;
	clear(g);
	g->meta = calloc(d->n, sizeof(*g->meta));
	if (!g->meta)
		return;
	strcpy(g->directory, d->path);
	g->count = d->n;
	for (unsigned i = 0; i < d->n; i++)
		if (!d->e[i].dir) {
			g->meta[i].name = strdup(d->e[i].name);
			if (!g->meta[i].name) {
				clear(g);
				return;
			}
		}
	start(g);
}
static void column(const struct grid *g, unsigned i, int *x, int *w) {
	*x = (int)(i % 3) * g->surface->width / 3;
	*w = (int)(i % 3 + 1) * g->surface->width / 3 - *x;
}
static void draw(struct grid *g, unsigned i, unsigned pos, bool ready) {
	struct fw89_surface *s = g->surface;
	struct files_entry *e = &g->folder->e[pos];
	int x, w, h = g->cell_h - 1, y = (int)(i / 3) * g->cell_h;
	column(g, i, &x, &w);
	w -= i % 3 < 2; /* a line between the tiles, none at the screen's edge */
	bool focus = pos == g->folder->at;
	uint16_t ink = fw89_theme_color(FW89_COLOR_TEXT_SECONDARY), accent = fw89_theme_color(FW89_COLOR_ACCENT),
	         bg = fw89_theme_color(FW89_COLOR_SURFACE);
	fw89_surface_fill_rectangle(s, x, y, w, h, focus ? accent : fw89_theme_color(FW89_COLOR_DIVIDER));
	int pad = focus ? 3 : 1;
	fw89_surface_fill_rectangle(s, x + pad, y + pad, w - pad * 2, h - pad * 2, bg);
	struct tile *t = g->tiles + i;
	if (ready && t->pixels) {
		int tw = t->w, th = t->h, r = t->turn;
		int left = x + (w - (r % 2 ? th : tw)) / 2, top = y + (h - (r % 2 ? tw : th)) / 2;
		for (int a = 0; a < th; a++)
			for (int b = 0; b < tw; b++) {
				int dx = r == 1 ? th - 1 - a : r == 2 ? tw - 1 - b : r == 3 ? a : b;
				int dy = r == 1 ? b : r == 2 ? th - 1 - a : r == 3 ? tw - 1 - b : a;
				s->pixels[(top + dy) * s->stride + left + dx] = t->pixels[a * tw + b];
			}
	} else if (e->dir) {
		fw89_surface_fill_rectangle(s, x + w / 5, y + h / 3, w * 3 / 5, h * 2 / 5, accent);
		fw89_surface_fill_rectangle(s, x + w / 5, y + h / 4, w / 4, h / 6, accent);
	} else {
		fw89_surface_fill_rectangle(s, x + w / 3, y + h / 4, w / 3, h / 2, ink);
		for (int a = 0; a < 3; a++)
			fw89_surface_fill_rectangle(s, x + w / 3 + 2, y + h / 3 + a * h / 8, w / 3 - 4, 1, bg);
	}
	if (!e->dir && fw89_file_get_kind(e->name) == FW89_FILE_VIDEO) {
		fw89_surface_fill_rectangle(s, x + w - 14, y + h - 14, 11, 11, 0);
		for (int a = 0; a < 4; a++)
			fw89_surface_fill_rectangle(s, x + w - 11 + a, y + h - 12 + a, 1, 7 - 2 * a, 0xffff);
	}
	if (e->marked) {
		fw89_surface_fill_rectangle(s, x + 3, y + 3, 12, 12, accent);
		fw89_surface_draw_line(s, x + 5, y + 9, x + 8, y + 12, 0xffff);
		fw89_surface_draw_line(s, x + 8, y + 12, x + 13, y + 6, 0xffff);
	}
}
static void counter(fw89_screen *s, struct files_folder *d) {
	char count[32];
	snprintf(count, sizeof(count), "%u/%u", d->at + 1, d->n);
	fw89_screen_set_title_badge(s, count);
}
void files_grid_focus(fw89_screen *s, unsigned pos) {
	struct files_folder *d = fw89_screen_data(s);
	unsigned old = d->at;
	if (old == pos)
		return;
	d->at = pos;
	struct grid *g = d->grid;
	if (!g || !g->valid || atomic_load(&g->cancel) || pos / PAGE != old / PAGE ||
	        g->base != pos / PAGE * PAGE) {
		fw89_screen_rebuild(s);
		return;
	}
	/* Keep the decoded page and invalidate only the two changed cells. */
	for (unsigned j = 0; j < 2; j++) {
		unsigned at = j ? pos : old, i = at - g->base;
		draw(g, i, at, i < g->shown);
		int x, w;
		column(g, i, &x, &w);
		fw89_element_redraw_image_part(s, g->image, x, (int)(i / 3) * g->cell_h, w, g->cell_h);
	}
	fw89_element_set_text(s, g->caption, d->e[pos].name);
	counter(s, d);
}
bool files_grid(fw89_screen *s) {
	struct files_folder *d = fw89_screen_data(s);
	struct grid *g = get(d);
	if (!g)
		return false;
	int w, h;
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_panel_get_inner_size(s, &w, &h);
	h -= fw89_display_is_square() ? 12 : 22;
	int cell_w = w / 3, cell_h = h / 3;
	if (cell_w < 18 || cell_h < 18)
		return false;
	if (!g->surface || g->surface->width != w || g->surface->height != cell_h * 3) {
		fw89_surface_destroy(g->surface);
		g->surface = fw89_surface_create(w, cell_h * 3);
		if (!g->surface)
			return false;
	}
	unsigned base = d->at / PAGE * PAGE;
	if (g->valid && (base != g->base || g->cell_w != cell_w || g->cell_h != cell_h))
		files_grid_cancel(d);
	if (!g->busy && !g->valid) {
		g->base = base;
		g->cell_w = cell_w;
		g->cell_h = cell_h;
		g->valid = true;
		bool media = false;
		for (unsigned i = 0; i < PAGE && base + i < d->n; i++) {
			struct files_entry *e = d->e + base + i;
			if (e->dir)
				continue;
			int kind = fw89_file_get_kind(e->name);
			if (kind != FW89_FILE_VIDEO && kind != FW89_FILE_PICTURE)
				continue;
			struct tile *t = g->tiles + i;
			if (!fw89_path_join(d->path, e->name, t->path, sizeof(t->path))) {
				t->kind = kind;
				media = true;
			}
		}
		if (media)
			start(g);
	}
	bool ready = g->valid && g->base == base && !atomic_load(&g->cancel);
	fw89_surface_fill_rectangle(g->surface, 0, 0, w, cell_h * 3, fw89_theme_color(FW89_COLOR_BACKGROUND));
	for (unsigned i = 0; i < PAGE && base + i < d->n; i++)
		draw(g, i, base + i, ready && i < g->shown);
	counter(s, d);
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_0);
	g->image =
	        fw89_panel_add_image(s, root, 0, g->surface->pixels, w, cell_h * 3, g->surface->stride);
	g->caption = fw89_panel_add_text(s, root, FW89_ELEMENT_FILL | FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT, d->e[d->at].name);
	return true;
}
