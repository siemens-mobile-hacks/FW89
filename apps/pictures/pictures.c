/* SPDX-License-Identifier: MIT */
/*
 * Pictures: the viewer Files opens pictures in (doc/ui/README.md, "Pictures"). One screen, the
 * picture between the bars or full screen, and its Info screen. Everything slow runs on threads
 * of its own: the folder's listing, and decodes (fw89/picture.h). Opening a picture decodes a
 * copy of exactly the size it is shown in, showing a JPEG's Exif thumbnail first; the pictures
 * before and after it are decoded too while the viewer is idle, and a few such copies are kept, so
 * stepping and coming back show them at once. Another view (full screen, a turn) shows the copy
 * there is, scaled, until one of its own size is decoded. A zoom shows the copy it has enlarged at once and decodes a
 * sharper one (the whole picture, or a window around the view) behind it. An animation's thread
 * keeps decoding the next frame while the screen shows one.
 */
#include <fw89/system/app.h>
#include <fw89/system/picture.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <fw89/fw89.h>
#include <fw89/system/download.h>

#include <fw89/system/file_actions.h>

#define PATH_MAX_LEN 512
#define ZOOM_PIXELS  (1024u * 1024u) /* an animation's copy, for every zoom */
#define POLL_MS      20
/* The progress dialog, only for slow decodes: drawing it takes some 100 ms from the decode. */
#define SHOW_AFTER_MS 1000
#define PROGRESS_MS   500 /* between its updates: each redraws the dialog */
#define STACK_SIZE    (64 * 1024)
#define BG_RGB        0xFFFFFF /* under transparent pixels */
#define MAX_VIEW      480
#define MAX_LEVELS    12
#define CACHE_N       6
#define CACHE_BYTES   (640u * 1024u) /* the copies kept: four that fill the screen */
/* Below the UI and powerd (100), which a decode of many seconds would otherwise starve until the
   watchdog switches the phone off; above mediad's scans (90). */
#define JOB_PRIORITY 95
/* The folder's listing gives way to the decode of the picture that was opened. */
#define LIST_PRIORITY 94

struct rect {
	uint32_t x, y, w, h;
};

static bool spawn(void *(*fn)(void *), void *arg, int priority) {
	pthread_attr_t attr;
	pthread_t t;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	struct sched_param sp = {.sched_priority = priority};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int r = pthread_create(&t, &attr, fn, arg);
	if (r == EPERM) {
		/* The host refuses real-time threads to a user. */
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		r = pthread_create(&t, &attr, fn, arg);
	}
	pthread_attr_destroy(&attr);
	return r == 0;
}

/* The square root, for 0 < x <= 1 (no libm). */
static float root(float x) {
	float r = 1;
	for (int i = 0; i < 24; i++)
		r = (r + x / r) / 2;
	return r;
}

static uint32_t anim_box(const struct fw89_picture_info *i) {
	float px = (float)i->width * (float)i->height;
	uint32_t side = i->width > i->height ? i->width : i->height;
	if (px > ZOOM_PIXELS)
		side = (uint32_t)((float)side * root((float)ZOOM_PIXELS / px));
	return side;
}

/* --- Decoding threads ------------------------------------------------------------------------- */

enum job_kind {
	JOB_OPEN,     /* the picture shown: its info, a JPEG's thumbnail, the fitted copy, frames */
	JOB_PREFETCH, /* a neighbour's fitted copy, for the cache; none for an animation */
	JOB_SHARP,    /* a sharper copy of the picture shown, or of its part rect */
	JOB_REFIT,    /* the fitted copy of the picture shown, for another view or turn */
};

/* The file as it was when its decode started: another one under its name differs. */
struct stamp {
	off_t size;
	time_t mtime;
};

static bool store_preview(const char *path) {
	return !strcmp(path, "/card" STORE_SHOT) || !strcmp(path, "/data" STORE_SHOT);
}

static const char *picture_label(const char *path) {
	if (store_preview(path))
		return fw89_tr("market.shots");
	return fw89_path_file_name(path);
}

static struct stamp stamp_of(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 ? (struct stamp){st.st_size, st.st_mtime} : (struct stamp){-1, 0};
}

static bool same_file(struct stamp a, struct stamp b) {
	return a.size == b.size && a.mtime == b.mtime;
}

/* Shared by the screen and the thread; the last of the two to let go frees it. */
struct job {
	atomic_int notify;
	atomic_int refs;
	atomic_bool cancel;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	char path[PATH_MAX_LEN];
	struct stamp stamp;
	uint32_t max_w, max_h; /* the view; JOB_SHARP, JOB_REFIT: the box for the picture unturned */
	unsigned turns;        /* the user's */
	struct rect rect;      /* JOB_SHARP: the part, in the picture's pixels */
	bool crop;
	uint32_t started;
	/* Under lock. */
	enum job_kind kind;
	bool have_info, done, fresh, preview; /* preview: the frame is a JPEG's thumbnail */
	int err;
	unsigned permille;
	struct fw89_picture_info info;
	uint16_t *frame; /* w x h: the newest frame */
	uint32_t w, h, delay_ms, mem_peak, ms;
};

static void job_put(struct job *j) {
	if (atomic_fetch_sub(&j->refs, 1) != 1)
		return;
	pthread_mutex_destroy(&j->lock);
	pthread_cond_destroy(&j->cond);
	free(j->frame);
	free(j);
}

static bool job_progress(unsigned permille, void *ctx) {
	struct job *j = ctx;
	pthread_mutex_lock(&j->lock);
	if (j->permille / 50 != permille / 50)
		fw89_app_post(atomic_load(&j->notify));
	j->permille = permille;
	pthread_mutex_unlock(&j->lock);
	return !atomic_load(&j->cancel);
}

/* Hands a frame over once the screen has taken the one before. */
static bool job_hand(struct job *j, const struct fw89_picture *p, bool preview) {
	pthread_mutex_lock(&j->lock);
	while (j->fresh && !atomic_load(&j->cancel))
		pthread_cond_wait(&j->cond, &j->lock);
	bool go = !atomic_load(&j->cancel);
	if (go && (!j->frame || j->w * j->h != p->width * p->height)) {
		free(j->frame);
		j->frame = malloc((size_t)p->width * p->height * 2);
		if (!j->frame) {
			j->err = -ENOMEM;
			go = false;
		}
	}
	if (go) {
		memcpy(j->frame, p->pixels, (size_t)p->width * p->height * 2);
		j->w = p->width;
		j->h = p->height;
		j->delay_ms = p->frame_ms;
		j->preview = preview;
		j->fresh = true;
		fw89_app_post(atomic_load(&j->notify));
	}
	pthread_mutex_unlock(&j->lock);
	return go;
}

/* The view as a box for the picture before its turns. */
static void turn_box(unsigned turns, uint32_t *w, uint32_t *h) {
	if (turns & 1) {
		uint32_t t = *w;
		*w = *h;
		*h = t;
	}
}

static void *job_run(void *arg) {
	struct job *j = arg;
	struct fw89_picture_info info = {.width = j->rect.w, .height = j->rect.h};
	bool anim = false;
	int err = 0;
	if (j->kind < JOB_SHARP && fw89_picture_get_info(j->path, &info) == 0) {
		anim = (info.animated) && info.frame_count > 1;
		turn_box(info.quarter_turns + j->turns, &j->max_w, &j->max_h);
		pthread_mutex_lock(&j->lock);
		j->info = info;
		j->have_info = true;
		/* A prefetch the screen has adopted (the user stepped to it) is the open job now. */
		if (info.unsupported)
			err = -ENOTSUP;
		else if (anim && j->kind == JOB_PREFETCH)
			err = -EAGAIN;
		bool thumb = j->kind == JOB_OPEN && !anim && info.format == FW89_PICTURE_JPEG;
		pthread_mutex_unlock(&j->lock);
		struct fw89_picture *p = NULL;
		struct fw89_picture_options o = {.max_width = j->max_w,
		        .max_height = j->max_h,
		        .background_rgb = BG_RGB,
		        .mode = FW89_PICTURE_MODE_PREVIEW};
		if (!err && thumb && fw89_picture_open(j->path, &o, &p) == 0) {
			job_hand(j, p, true);
			fw89_picture_close(p);
		}
	}
	struct fw89_picture *p = NULL;
	if (!err) {
		/* An animation has one copy, for every zoom: its frames are decoded at that size. */
		struct fw89_picture_options o = {.max_width = anim ? anim_box(&info) : j->max_w,
		        .max_height = anim ? anim_box(&info) : j->max_h,
		        .background_rgb = BG_RGB,
		        .progress = job_progress,
		        .context = j,
		        /* Not for a smaller copy, which it makes up to twice as large as asked. */
		        .mode = !anim && info.width <= j->max_w && info.height <= j->max_h
		                         ? FW89_PICTURE_MODE_FAST
		                         : 0};
		if (j->crop) {
			o.crop_enabled = true;
			o.crop.x = j->rect.x;
			o.crop.y = j->rect.y;
			o.crop.width = j->rect.w;
			o.crop.height = j->rect.h;
		}
		err = fw89_picture_open(j->path, &o, &p);
	}
	pthread_mutex_lock(&j->lock);
	if (!err) {
		j->info = p->info;
		j->have_info = true;
		j->mem_peak = p->peak_memory_bytes;
		j->ms = fw89_uptime_ms() - j->started;
	}
	j->err = err;
	pthread_mutex_unlock(&j->lock);
	bool go = !err && job_hand(j, p, false);
	pthread_mutex_lock(&j->lock);
	j->done = true;
	fw89_app_post(atomic_load(&j->notify));
	pthread_mutex_unlock(&j->lock);
	if (go && (p->info.animated) && p->info.frame_count > 1)
		while (fw89_picture_load_next_frame(p) == 0 && job_hand(j, p, false))
			;
	if (p)
		fw89_picture_close(p);
	job_put(j);
	return NULL;
}

static struct job *job_start(enum job_kind kind, const char *path, uint32_t max_w, uint32_t max_h) {
	struct job *j = calloc(1, sizeof(*j));
	if (!j)
		return NULL;
	snprintf(j->path, sizeof(j->path), "%s", path);
	if (kind != JOB_SHARP)
		j->stamp = stamp_of(path);
	j->kind = kind;
	j->max_w = max_w;
	j->max_h = max_h;
	j->started = fw89_uptime_ms();
	atomic_init(&j->notify, 0);
	atomic_init(&j->refs, 2);
	atomic_init(&j->cancel, false);
	pthread_mutex_init(&j->lock, NULL);
	pthread_cond_init(&j->cond, NULL);
	return j;
}

static struct job *job_go(struct job *j) {
	if (j && !spawn(job_run, j, JOB_PRIORITY)) {
		pthread_mutex_destroy(&j->lock);
		pthread_cond_destroy(&j->cond);
		free(j);
		return NULL;
	}
	return j;
}

static void job_stop(struct job *j) {
	if (!j)
		return;
	pthread_mutex_lock(&j->lock);
	atomic_store(&j->cancel, true);
	pthread_cond_broadcast(&j->cond);
	pthread_mutex_unlock(&j->lock);
	job_put(j);
}

/* The job's news: whether it has ended and whether it has a frame. */
static void job_news(struct job *j, bool *done, bool *fresh, int *err) {
	pthread_mutex_lock(&j->lock);
	*done = j->done;
	*fresh = j->fresh;
	*err = j->err;
	pthread_mutex_unlock(&j->lock);
}

/* Takes a still's frame over (the caller holds j->lock). */
static uint16_t *job_take(struct job *j) {
	uint16_t *px = j->frame;
	j->frame = NULL;
	j->fresh = false;
	pthread_cond_signal(&j->cond);
	return px;
}

/* --- The folder's listing --------------------------------------------------------------------- */

struct lister {
	atomic_int notify;
	atomic_int refs;
	atomic_bool cancel, done;
	char dir[PATH_MAX_LEN], self[PATH_MAX_LEN];
	char **names;
	unsigned n;
};

static void lister_put(struct lister *l) {
	if (atomic_fetch_sub(&l->refs, 1) != 1)
		return;
	for (unsigned i = 0; i < l->n; i++)
		free(l->names[i]);
	free(l->names);
	free(l);
}

static int by_name(const void *a, const void *b) {
	return fw89_name_compare(*(char *const *)a, *(char *const *)b);
}

/* The pictures in the folder, self among them even if its name isn't a picture's. */
static void *lister_run(void *arg) {
	struct lister *l = arg;
	unsigned cap = 0;
	DIR *d = opendir(l->dir);
	struct dirent *e;
	while (d && !atomic_load(&l->cancel) && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || (!fw89_picture_name(e->d_name) && strcmp(e->d_name, l->self)))
			continue;
		if (l->n == cap) {
			char **m = realloc(l->names, (cap = cap ? cap * 2 : 32) * sizeof(*m));
			if (!m)
				break;
			l->names = m;
		}
		if ((l->names[l->n] = strdup(e->d_name)) != NULL)
			l->n++;
	}
	if (d)
		closedir(d);
	if (!atomic_load(&l->cancel))
		qsort(l->names, l->n, sizeof(*l->names), by_name);
	atomic_store(&l->done, true);
	fw89_app_post(atomic_load(&l->notify));
	lister_put(l);
	return NULL;
}

static void lister_stop(struct lister *l) {
	if (!l)
		return;
	atomic_store(&l->cancel, true);
	lister_put(l);
}

/* --- The viewer ------------------------------------------------------------------------------- */

struct copy {
	uint16_t *px;
	uint32_t w, h;
	struct rect r; /* what it shows, in the picture's pixels */
};

/* Another picture's fitted copy, kept. */
struct cached {
	char path[PATH_MAX_LEN];
	struct stamp stamp;
	struct copy c;
	struct fw89_picture_info info;
	uint32_t took, peak, used;
};

enum option {
	FULL_SCREEN,
	ZOOM_IN,
	ZOOM_OUT,
	ROTATE,
	INFO,
	WALLPAPER,
	OWN_OPTIONS, /* then enum file_action's */
	OPTIONS = OWN_OPTIONS + FILE_ACTIONS
};

struct viewer {
	fw89_app *app;
	fw89_screen *s;
	fw89_element img;
	fw89_screen *info_s; /* the Info screen while it is open */
	uint16_t *view;
	int vw, vh;
	bool full, building, has_img, paused; /* has_img: img is on the screen */
	bool reopen;                          /* the pause ended the open job */
	char pill[24];                        /* the title's pill: "2/5", or the zoom */
	uint8_t offered[OPTIONS];             /* what each row of the options does */
	uint16_t centre;                      /* the centre softkey's icon */
	int poll, frame_timer;
	/* The folder's pictures, by name; or Gallery's, in its order, with an empty dir. */
	char dir[PATH_MAX_LEN];
	char **names;
	unsigned n, at;
	struct lister *lister;
	char path[PATH_MAX_LEN];
	/* The picture. */
	struct stamp stamp; /* the file fit is from */
	struct job *job, *sharp, *prefetch;
	bool shown_progress, fit_temp, cached, retried; /* fit_temp: the thumbnail, for now */
	unsigned progress_pct;
	uint32_t started, due, progress_at;
	uint32_t first, took, mem_peak; /* ms to the first copy and to the fitted one; heap peak */
	uint32_t sharp_started, sharp_took, sharp_peak, render_ms;
	float sharp_need;
	unsigned tried; /* the neighbours prefetched: 1 the next, 2 the one before */
	int err;
	bool have_info;
	int zoom_err; /* a sharper copy could not be decoded */
	struct fw89_picture_info info;
	struct copy fit, zoom; /* zoom: sharper, of the whole picture or a window */
	unsigned turns;        /* the user's quarter turns, clockwise */
	unsigned level;        /* 0: fit */
	float scale;           /* of the original, on the screen */
	int32_t cx, cy;        /* the view's centre on the turned, scaled picture */
	struct cached cache[CACHE_N];
	uint32_t tick;
	/* draw_copy's: each column's edges on the copy, in STEPs (col0 -1: not this copy's), and the
	   reciprocal of their distance; a row of the copy scaled to the columns; the sums of a row. */
	int32_t col0[MAX_VIEW], col1[MAX_VIEW];
	uint32_t inv[MAX_VIEW], sum[MAX_VIEW][3];
	uint16_t line[MAX_VIEW][3];
};

static struct viewer *viewer_of(fw89_app *app) {
	return fw89_app_data(app);
}

static unsigned total_turns(const struct viewer *v) {
	return (v->info.quarter_turns + v->turns) & 3;
}

static void oriented(const struct viewer *v, uint32_t w, uint32_t h, uint32_t *ow, uint32_t *oh) {
	bool odd = total_turns(v) & 1;
	*ow = odd ? h : w;
	*oh = odd ? w : h;
}

/* r, a rectangle of a w x h picture, on the picture turned t quarters clockwise. */
static struct rect rect_turn(unsigned t, uint32_t w, uint32_t h, struct rect r) {
	switch (t & 3) {
		case 1:
			return (struct rect){h - r.y - r.h, r.x, r.h, r.w};
		case 2:
			return (struct rect){w - r.x - r.w, h - r.y - r.h, r.w, r.h};
		case 3:
			return (struct rect){r.y, w - r.x - r.w, r.h, r.w};
		default:
			return r;
	}
}

static bool inside(struct rect a, struct rect b) {
	return a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h;
}

static bool animated(const struct viewer *v) {
	return (v->info.animated) && v->info.frame_count > 1;
}

static bool zoomed(const struct viewer *v) {
	return v->level > 0;
}

static float fit_scale(const struct viewer *v) {
	uint32_t ow, oh;
	oriented(v, v->info.width, v->info.height, &ow, &oh);
	float s = (float)v->vw / (float)ow, t = (float)v->vh / (float)oh;
	s = s < t ? s : t;
	return s < 1 ? s : 1;
}

/* The zoom levels: fit, doublings of it below 1:1, 1:1 and 2:1 (a picture that fits: 1:1, 2:1
   and 4:1). An animation's 1:1 is its copy's pixel when it is large. *centre: Centre's level,
   1:1, or 2:1 for a picture that fits. */
static unsigned levels(const struct viewer *v, float *out, unsigned *centre) {
	float one = 1, f = fit_scale(v);
	float px = (float)v->info.width * (float)v->info.height;
	if (animated(v) && px > ZOOM_PIXELS)
		one = root((float)ZOOM_PIXELS / px);
	unsigned n = 0;
	out[n++] = f;
	if (f >= one * 0.99f) {
		out[n++] = 2 * f;
		out[n++] = 4 * f;
		*centre = 1;
		return n;
	}
	for (float x = 2 * f; x < one / 1.1f && n < MAX_LEVELS - 2; x *= 2)
		out[n++] = x;
	*centre = n;
	out[n++] = one;
	out[n++] = 2 * one;
	return n;
}

/* The size of a w x h picture fitted into a box, as the decoders make it (pic_fit). */
static void fit_size(uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, uint32_t *tw, uint32_t *th) {
	*tw = w;
	*th = h;
	if ((uint64_t)w * bh > (uint64_t)h * bw) {
		if (w > bw) {
			*tw = bw;
			*th = (uint32_t)(((uint64_t)h * bw + w / 2) / w);
		}
	} else if (h > bh) {
		*th = bh;
		*tw = (uint32_t)(((uint64_t)w * bh + h / 2) / h);
	}
	*tw = *tw ? *tw : 1;
	*th = *th ? *th : 1;
}

/* Whether a w x h copy of a picture is the one to show in Fit, its pixels the screen's. An
   animation has one copy for every view, and a thumbnail that stands in for a picture is all there
   is of it. */
static bool fits(const struct viewer *v, const struct fw89_picture_info *i, unsigned turns,
        uint32_t w, uint32_t h) {
	uint32_t bw = (uint32_t)v->vw, bh = (uint32_t)v->vh, tw, th;
	if (((i->animated) && i->frame_count > 1) || (i->is_preview))
		return true;
	turn_box(i->quarter_turns + turns, &bw, &bh);
	fit_size(i->width, i->height, bw, bh, &tw, &th);
	return w == tw && h == th;
}

/* The scaled, turned picture's size on the screen, and the part of it the view shows. */
struct place {
	int32_t dw, dh, x0, y0, left, top, nx, ny;
	uint32_t ow, oh;
};

/* The size on the screen of the picture, turned ow x oh, at the scale. */
static void shown_size(const struct viewer *v, uint32_t ow, uint32_t oh, int32_t *dw, int32_t *dh) {
	uint32_t w = (uint32_t)((float)ow * v->scale + 0.5f), h = (uint32_t)((float)oh * v->scale + 0.5f);
	if (!zoomed(v))
		fit_size(ow, oh, (uint32_t)v->vw, (uint32_t)v->vh, &w, &h);
	*dw = w ? (int32_t)w : 1;
	*dh = h ? (int32_t)h : 1;
}

static struct place place_of(const struct viewer *v) {
	struct place p = {0};
	oriented(v, v->info.width, v->info.height, &p.ow, &p.oh);
	shown_size(v, p.ow, p.oh, &p.dw, &p.dh);
	if (p.dw <= v->vw)
		p.x0 = (v->vw - p.dw) / 2;
	else
		p.left = v->cx - v->vw / 2;
	if (p.dh <= v->vh)
		p.y0 = (v->vh - p.dh) / 2;
	else
		p.top = v->cy - v->vh / 2;
	p.nx = p.dw < v->vw ? p.dw : v->vw;
	p.ny = p.dh < v->vh ? p.dh : v->vh;
	return p;
}

/* The part of the picture the view shows, in the picture's own pixels. */
static struct rect view_rect(const struct viewer *v) {
	struct place p = place_of(v);
	uint32_t x0 = (uint32_t)((uint64_t)p.left * p.ow / (uint32_t)p.dw),
	         y0 = (uint32_t)((uint64_t)p.top * p.oh / (uint32_t)p.dh);
	uint32_t x1 = (uint32_t)(((uint64_t)(p.left + p.nx) * p.ow + (uint32_t)p.dw - 1) /
	                         (uint32_t)p.dw),
	         y1 = (uint32_t)(((uint64_t)(p.top + p.ny) * p.oh + (uint32_t)p.dh - 1) /
	                         (uint32_t)p.dh);
	x1 = x1 > p.ow ? p.ow : x1;
	y1 = y1 > p.oh ? p.oh : y1;
	return rect_turn(4 - total_turns(v), p.ow, p.oh, (struct rect){x0, y0, x1 - x0, y1 - y0});
}

#define STEP 32 /* of a copy's pixel, for draw_copy's edges */

/* A line of the turned copy (cw x ch) scaled to the columns, each colour with 8 more bits. */
static void scale_line(struct viewer *v, const struct copy *c, unsigned t, uint32_t at, int32_t nx) {
	const uint16_t *px = t == 0   ? c->px + (size_t)at * c->w
	                     : t == 1 ? c->px + (size_t)(c->h - 1) * c->w + at
	                     : t == 2 ? c->px + (size_t)(c->h - 1 - at) * c->w + c->w - 1
	                              : c->px + c->w - 1 - at;
	ptrdiff_t by = t == 0 ? 1 : t == 1 ? -(ptrdiff_t)c->w : t == 2 ? -1 : (ptrdiff_t)c->w;
	for (int32_t x = 0; x < nx; x++) {
		int32_t a = v->col0[x], b = v->col1[x];
		uint32_t r = 0, g = 0, b_ = 0;
		if (a < 0)
			continue;
		for (int32_t u = a / STEP; u * STEP < b; u++) {
			int32_t from = u * STEP < a ? a : u * STEP, to = (u + 1) * STEP > b ? b : (u + 1) * STEP;
			uint32_t p = px[u * by], k = (uint32_t)(to - from);
			r += (p >> 11) * k;
			g += (p >> 5 & 63) * k;
			b_ += (p & 31) * k;
		}
		v->line[x][0] = (uint16_t)((uint64_t)r * v->inv[x] >> 24);
		v->line[x][1] = (uint16_t)((uint64_t)g * v->inv[x] >> 24);
		v->line[x][2] = (uint16_t)((uint64_t)b_ * v->inv[x] >> 24);
	}
}

static uint32_t reciprocal(uint32_t n) {
	return UINT32_MAX / n + (n > 1);
}

static uint32_t mean(uint32_t sum, uint32_t inv) {
	return (uint32_t)((uint64_t)sum * inv >> 32) >> 8;
}

/* The part of a copy's cn pixels, which show n of the picture's own from r on, under pixel at of a
   picture on pixels long scaled to dn: *a to *b in STEPs. False if it isn't wholly on the copy. */
static bool under(int64_t at, uint32_t on, int32_t dn, uint32_t r, uint32_t n, uint32_t cn,
        int32_t *a, int32_t *b) {
	int64_t p = at * on - (int64_t)r * dn, q = p + on, whole = (int64_t)n * dn;
	if (p < 0 || q > whole)
		return false;
	*a = (int32_t)((p * cn * STEP + whole / 2) / whole);
	*b = (int32_t)((q * cn * STEP + whole / 2) / whole);
	if (*b <= *a) {
		*a = *a < (int32_t)(cn * STEP) ? *a : (int32_t)(cn * STEP) - 1;
		*b = *a + 1;
	}
	return true;
}

/* Whether a copy's pixels are the screen's, but for one here and there. */
static bool same_size(uint32_t on, int32_t dn, uint32_t n, uint32_t cn) {
	int64_t copy = (int64_t)cn * on, screen = (int64_t)n * dn, d = copy - screen;
	return (d < 0 ? -d : d) * 100 <= screen;
}

/* One copy into the view: each screen pixel the mean of the copy under it, by area, so an enlarged
   copy keeps its pixels with even edges; a copy of the size shown is copied. A copy of a part
   draws only the screen pixels that lie wholly on it. */
static void draw_copy(struct viewer *v, const struct copy *c, struct place p) {
	unsigned t = total_turns(v);
	struct rect r = rect_turn(t, v->info.width, v->info.height, c->r);
	uint32_t cw, ch;
	oriented(v, c->w, c->h, &cw, &ch);
	bool plain = same_size(p.ow, p.dw, r.w, cw) && same_size(p.oh, p.dh, r.h, ch);
	int32_t nx = p.nx < MAX_VIEW ? p.nx : MAX_VIEW;
	for (int32_t x = 0; x < nx; x++) {
		if (!under(p.left + x, p.ow, p.dw, r.x, r.w, cw, &v->col0[x], &v->col1[x]))
			v->col0[x] = -1;
		else if (plain)
			v->col0[x] = (v->col0[x] + v->col1[x]) / 2 / STEP;
		else
			v->inv[x] = reciprocal((uint32_t)(v->col1[x] - v->col0[x]));
	}
	int32_t have = -1; /* the copy's row in line */
	for (int32_t y = 0; y < p.ny; y++) {
		uint16_t *o = v->view + (size_t)(p.y0 + y) * v->vw + p.x0;
		int32_t a, b;
		if (!under(p.top + y, p.oh, p.dh, r.y, r.h, ch, &a, &b))
			continue;
		if (plain) {
			uint32_t row = (uint32_t)((a + b) / 2 / STEP);
			for (int32_t x = 0; x < nx; x++)
				if (v->col0[x] >= 0) {
					uint32_t u = (uint32_t)v->col0[x];
					o[x] = t == 0   ? c->px[(size_t)row * c->w + u]
					       : t == 1 ? c->px[(size_t)(c->h - 1 - u) * c->w + row]
					       : t == 2 ? c->px[(size_t)(c->h - 1 - row) * c->w + c->w - 1 - u]
					                : c->px[(size_t)u * c->w + c->w - 1 - row];
				}
			continue;
		}
		memset(v->sum, 0, sizeof(v->sum[0]) * (size_t)nx);
		for (int32_t row = a / STEP; row * STEP < b; row++) {
			int32_t from = row * STEP < a ? a : row * STEP,
			        to = (row + 1) * STEP > b ? b : (row + 1) * STEP;
			if (row != have)
				scale_line(v, c, t, (uint32_t)row, nx);
			have = row;
			for (int32_t x = 0; x < nx; x++)
				for (unsigned i = 0; i < 3; i++)
					v->sum[x][i] += v->line[x][i] * (uint32_t)(to - from);
		}
		uint32_t inv = reciprocal((uint32_t)(b - a)), half = (uint32_t)(b - a) * 128;
		for (int32_t x = 0; x < nx; x++)
			if (v->col0[x] >= 0)
				o[x] = (uint16_t)(mean(v->sum[x][0] + half, inv) << 11 |
				                  mean(v->sum[x][1] + half, inv) << 5 |
				                  mean(v->sum[x][2] + half, inv));
	}
}

/* Draws the picture into the view: the fitted copy, and over it the sharper one when zoomed. */
static void render(struct viewer *v) {
	if (!v->has_img || !v->view || !v->s)
		return;
	uint32_t t0 = fw89_uptime_ms();
	memset(v->view, 0, (size_t)v->vw * v->vh * 2);
	if (v->fit.px) {
		struct place p = place_of(v);
		draw_copy(v, &v->fit, p);
		if (zoomed(v) && v->zoom.px)
			draw_copy(v, &v->zoom, p);
	}
	fw89_element_redraw_image(v->s, v->img);
	v->render_ms = fw89_uptime_ms() - t0;
}

/* Keeps the view's centre on the picture after a zoom, a turn or a pan. */
static void clamp_centre(struct viewer *v) {
	uint32_t ow, oh;
	oriented(v, v->info.width, v->info.height, &ow, &oh);
	int32_t dw, dh;
	shown_size(v, ow, oh, &dw, &dh);
	int32_t hx = v->vw / 2, hy = v->vh / 2;
	v->cx = dw <= v->vw                 ? dw / 2
	        : v->cx < hx                ? hx
	        : v->cx > dw - (v->vw - hx) ? dw - (v->vw - hx)
	                                    : v->cx;
	v->cy = dh <= v->vh                 ? dh / 2
	        : v->cy < hy                ? hy
	        : v->cy > dh - (v->vh - hy) ? dh - (v->vh - hy)
	                                    : v->cy;
}

static void subst(char *buf, size_t len, const char *key, const char *name, const char *value) {
	char k[16];
	const char *t = fw89_tr(key), *at;
	snprintf(k, sizeof(k), "{%s}", name);
	if ((at = strstr(t, k)) != NULL)
		snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, value, at + strlen(k));
	else
		snprintf(buf, len, "%s", t);
}

static bool can_zoom(const struct viewer *v) {
	return v->fit.px && !v->fit_temp && !v->err;
}

static uint16_t centre_icon(const struct viewer *v) {
	if (v->err == -ECANCELED)
		return FW89_ICON_PLAY;
	if (!can_zoom(v))
		return FW89_ICON_NONE;
	return zoomed(v) ? FW89_ICON_MAGNIFYING_GLASS_MINUS : FW89_ICON_MAGNIFYING_GLASS_PLUS;
}

/* The pill and the centre softkey are the screen's: new ones outside its build rebuild it.
   Returns true if it did. */
static bool update_bars(struct viewer *v) {
	char pill[sizeof(v->pill)] = "";
	if (zoomed(v) && v->fit.px)
		snprintf(pill, sizeof(pill), "%u%%", (unsigned)(v->scale * 100 + 0.5f));
	else if (v->n > 1)
		snprintf(pill, sizeof(pill), "%u/%u", v->at + 1, v->n);
	if (v->building) {
		memcpy(v->pill, pill, sizeof(pill));
		fw89_screen_set_title_badge(v->s, pill);
		return false;
	}
	if (v->s && (strcmp(pill, v->pill) || centre_icon(v) != v->centre)) {
		fw89_screen_rebuild(v->s);
		return true;
	}
	return false;
}

static void poll(void *ctx);

/* Workers retain only a revocable listener ID. Recheck after binding so
 * an already completed frame or listing cannot miss its first signal. */
static void watch(struct viewer *v) {
	if (v->paused || !(v->job || v->sharp || v->prefetch || v->lister))
		return;
	if (v->poll <= 0)
		v->poll = fw89_app_listen(v->app, poll, v);
	if (v->poll > 0) {
		if (v->job)
			atomic_store(&v->job->notify, v->poll);
		if (v->sharp)
			atomic_store(&v->sharp->notify, v->poll);
		if (v->prefetch)
			atomic_store(&v->prefetch->notify, v->poll);
		if (v->lister)
			atomic_store(&v->lister->notify, v->poll);
		fw89_app_post(v->poll);
		return;
	}
	/* No consumer for the jobs' results. In particular, an animation may be waiting
	      for the UI to take a frame. Leave a finished picture visible if we have one. */
	if (v->job && (!v->fit.px || v->fit_temp))
		v->err = -ENOMEM;
	if (v->sharp)
		v->zoom_err = -ENOMEM;
	if (v->shown_progress) {
		fw89_progress_dialog_close(v->s);
		v->shown_progress = false;
	}
	job_stop(v->job);
	job_stop(v->sharp);
	job_stop(v->prefetch);
	lister_stop(v->lister);
	v->job = v->sharp = v->prefetch = NULL;
	v->lister = NULL;
}

static void unwatch(struct viewer *v) {
	fw89_timer_stop(v->frame_timer);
	v->frame_timer = 0;
	fw89_timer_stop(v->poll);
	v->poll = 0;
}

/* --- Kept copies ------------------------------------------------------------------------------ */

static uint32_t cache_bytes(const struct viewer *v) {
	uint32_t n = 0;
	for (unsigned i = 0; i < CACHE_N; i++)
		n += v->cache[i].c.w * v->cache[i].c.h * 2;
	return n;
}

static void cache_drop(struct cached *e) {
	free(e->c.px);
	memset(e, 0, sizeof(*e));
}

static unsigned cache_clear(struct viewer *v) {
	unsigned n = 0;
	for (unsigned i = 0; i < CACHE_N; i++)
		if (v->cache[i].c.px) {
			cache_drop(&v->cache[i]);
			n++;
		}
	return n;
}

static bool cache_fits(const struct viewer *v, const struct cached *e) {
	return fits(v, &e->info, 0, e->c.w, e->c.h);
}

/* The kept copy of the file now at path, the one that fits the view if there are two; those of a
   file it replaced are dropped. */
static struct cached *cache_fresh(struct viewer *v, const char *path) {
	struct cached *best = NULL;
	struct stamp now = {0};
	bool asked = false;
	for (unsigned i = 0; i < CACHE_N; i++) {
		struct cached *e = &v->cache[i];
		if (!e->c.px || strcmp(e->path, path))
			continue;
		if (!asked)
			now = stamp_of(path);
		asked = true;
		if (!same_file(e->stamp, now))
			cache_drop(e);
		else if (!best || cache_fits(v, e))
			best = e;
	}
	return best;
}

/* Keeps c (taking it over), dropping others to make room: first those of another view (before or
   after a change to full screen, or turned), then the least recently used. */
static void cache_put(struct viewer *v, const char *path, struct stamp stamp, struct copy *c,
        const struct fw89_picture_info *info, uint32_t took, uint32_t peak) {
	uint32_t bytes = c->w * c->h * 2;
	bool fit = fits(v, info, 0, c->w, c->h), keep = bytes <= CACHE_BYTES && strlen(path) < PATH_MAX_LEN;
	for (unsigned i = 0; i < CACHE_N; i++) {
		struct cached *e = &v->cache[i];
		if (e->c.px && !strcmp(e->path, path) && e->c.w == c->w && e->c.h == c->h)
			cache_drop(e);
	}
	while (keep) {
		struct cached *old = NULL, *empty = NULL;
		bool old_fits = false;
		for (unsigned i = 0; i < CACHE_N; i++) {
			struct cached *x = &v->cache[i];
			if (!x->c.px) {
				empty = x;
				continue;
			}
			bool f = cache_fits(v, x);
			if (!old || (old_fits && !f) || (old_fits == f && x->used < old->used)) {
				old = x;
				old_fits = f;
			}
		}
		if (empty && cache_bytes(v) + bytes <= CACHE_BYTES) {
			snprintf(empty->path, sizeof(empty->path), "%s", path);
			empty->stamp = stamp;
			empty->c = *c;
			empty->info = *info;
			empty->took = took;
			empty->peak = peak;
			empty->used = ++v->tick;
			memset(c, 0, sizeof(*c));
			return;
		}
		if (old_fits && !fit)
			break;
		cache_drop(old);
	}
	free(c->px);
	memset(c, 0, sizeof(*c));
}

/* --- Zoom ------------------------------------------------------------------------------------- */

static void stop_prefetch(struct viewer *v) {
	job_stop(v->prefetch);
	v->prefetch = NULL;
	v->tried = 0;
}

/* v->fit from now on, the one before kept for its view. */
static void take_fit(struct viewer *v, struct copy c) {
	struct copy old = v->fit;
	v->fit = c;
	cache_put(v, v->path, v->stamp, &old, &v->info, v->took, v->mem_peak);
}

/* The fitted copy for the view and the turn as they are now: a kept one, or decoded behind the one
   shown. */
static void refit(struct viewer *v) {
	uint32_t w = (uint32_t)v->vw, h = (uint32_t)v->vh, tw, th;
	if (fits(v, &v->info, v->turns, v->fit.w, v->fit.h))
		return;
	turn_box(total_turns(v), &w, &h);
	if (v->sharp && v->sharp->kind == JOB_REFIT && v->sharp->max_w == w && v->sharp->max_h == h)
		return;
	job_stop(v->sharp);
	v->sharp = NULL;
	fit_size(v->info.width, v->info.height, w, h, &tw, &th);
	for (unsigned i = 0; i < CACHE_N; i++) {
		struct cached *e = &v->cache[i];
		if (e->c.px && e->c.w == tw && e->c.h == th && !strcmp(e->path, v->path) &&
		        same_file(e->stamp, v->stamp)) {
			struct copy c = e->c;
			memset(e, 0, sizeof(*e));
			take_fit(v, c);
			return;
		}
	}
	stop_prefetch(v);
	struct job *j = job_start(JOB_REFIT, v->path, w, h);
	if (j)
		j->rect = (struct rect){0, 0, v->info.width, v->info.height};
	v->sharp = job_go(j);
	v->sharp_need = 0;
	v->sharp_started = fw89_uptime_ms();
	watch(v);
}

/* A sharper copy than the fitted one for the view, decoded behind it unless there is one or it is
   on its way: the whole picture at the zoom if that is no more than four views, else a window of
   1.5 views around the view (a pan out of it decodes another). In Fit, the fitted copy. */
static void sharpen(struct viewer *v) {
	if (animated(v) || !can_zoom(v) || v->zoom_err || v->job)
		return;
	if (!zoomed(v)) {
		refit(v);
		return;
	}
	float need = v->scale < 1 ? v->scale : 1;
	if (need <= (float)v->fit.w / (float)v->info.width * 1.05f)
		return;
	struct rect view = view_rect(v);
	if (v->zoom.px && (float)v->zoom.w / (float)v->zoom.r.w >= need * 0.95f &&
	        inside(view, v->zoom.r))
		return;
	if (v->sharp && v->sharp_need >= need * 0.95f && inside(view, v->sharp->rect))
		return;
	uint32_t W = v->info.width, H = v->info.height;
	struct rect r = {0, 0, W, H};
	bool crop = (float)W * (float)H * need * need > 4.0f * (float)v->vw * (float)v->vh;
	if (crop) {
		uint32_t ww = view.w * 3 / 2, wh = view.h * 3 / 2;
		uint32_t mx = view.x + view.w / 2, my = view.y + view.h / 2;
		uint32_t x0 = mx > ww / 2 ? mx - ww / 2 : 0, y0 = my > wh / 2 ? my - wh / 2 : 0;
		uint32_t x1 = x0 + ww > W ? W : x0 + ww, y1 = y0 + wh > H ? H : y0 + wh;
		x0 = x1 > ww ? x1 - ww : 0;
		y0 = y1 > wh ? y1 - wh : 0;
		/* On a JPEG's 8-pixel grid, which its decoder's scales keep exactly. */
		x0 &= ~7u;
		y0 &= ~7u;
		x1 = (x1 + 7) & ~7u;
		y1 = (y1 + 7) & ~7u;
		r = (struct rect){x0, y0, (x1 > W ? W : x1) - x0, (y1 > H ? H : y1) - y0};
	}
	job_stop(v->sharp);
	stop_prefetch(v);
	uint32_t mw = (uint32_t)((float)r.w * need + 0.99f), mh = (uint32_t)((float)r.h * need + 0.99f);
	if (!crop && need < 1) {
		struct place p = place_of(v);
		mw = (uint32_t)p.dw;
		mh = (uint32_t)p.dh;
		turn_box(total_turns(v), &mw, &mh);
	}
	struct job *j = job_start(JOB_SHARP, v->path, mw ? mw : 1, mh ? mh : 1);
	if (j) {
		j->rect = r;
		j->crop = crop;
	}
	v->sharp = job_go(j);
	v->sharp_need = need;
	v->sharp_started = fw89_uptime_ms();
	watch(v);
}

static void set_level(struct viewer *v, unsigned level) {
	float l[MAX_LEVELS];
	unsigned centre, n = levels(v, l, &centre);
	if (level >= n)
		level = n - 1;
	float old = v->scale;
	v->level = level;
	v->scale = l[level];
	if (old > 0) {
		v->cx = (int32_t)((float)v->cx * v->scale / old);
		v->cy = (int32_t)((float)v->cy * v->scale / old);
	} else {
		v->cx = v->cy = 0;
	}
	clamp_centre(v);
	sharpen(v);
	if (!update_bars(v))
		render(v);
}

/* The level nearest to the scale shown; Fit stays Fit. */
static unsigned same_scale(const struct viewer *v) {
	float l[MAX_LEVELS];
	unsigned centre, n = levels(v, l, &centre), best = 1;
	if (!zoomed(v) || v->scale <= 0)
		return v->level;
	for (unsigned i = 2; i < n; i++)
		if (l[i] * l[best] <= v->scale * v->scale)
			best = i;
	return best;
}

static void free_copies(struct viewer *v) {
	free(v->fit.px);
	free(v->zoom.px);
	memset(&v->fit, 0, sizeof(v->fit));
	memset(&v->zoom, 0, sizeof(v->zoom));
}

static void error_text(const struct viewer *v, char *buf, size_t len) {
	switch (v->err) {
		case -EFBIG:
			snprintf(buf, len, "%s", fw89_tr("pictures.err_big"));
			break;
		case -ENOMEM:
			snprintf(buf, len, "%s", fw89_tr("pictures.err_memory"));
			break;
		case -EBADMSG:
			snprintf(buf, len, "%s", fw89_tr("pictures.err_damaged"));
			break;
		case -ENOTSUP:
			subst(buf, len, "pictures.err_kind", "fmt", fw89_picture_format_name(v->info.format));
			break;
		case -EINVAL:
			snprintf(buf, len, "%s", fw89_tr("pictures.err_not"));
			break;
		default:
			snprintf(buf, len, "%s", fw89_tr("pictures.err_read"));
			break;
	}
}

static void cancelled(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	v->shown_progress = false;
	job_stop(v->job);
	v->job = NULL;
	free_copies(v);
	v->err = -ECANCELED;
	fw89_screen_rebuild(s);
}

static void start_open(struct viewer *v) {
	struct job *j = job_start(JOB_OPEN, v->path, (uint32_t)v->vw, (uint32_t)v->vh);
	if (j)
		j->turns = v->turns;
	v->job = job_go(j);
	if (v->job)
		v->stamp = v->job->stamp;
	else
		v->err = -ENOMEM;
	watch(v);
}

/* --- The jobs' news, on the UI thread --------------------------------------------------------- */

static void poll_list(struct viewer *v) {
	struct lister *l = v->lister;
	if (!l || !atomic_load(&l->done))
		return;
	v->lister = NULL;
	if (l->n) {
		const char *self = fw89_path_file_name(v->path);
		for (unsigned i = 0; i < v->n; i++)
			free(v->names[i]);
		free(v->names);
		v->names = l->names;
		v->n = l->n;
		v->at = 0;
		for (unsigned i = 0; i < v->n; i++)
			if (!strcmp(v->names[i], self))
				v->at = i;
		l->names = NULL;
		l->n = 0;
	}
	lister_put(l);
	update_bars(v);
}

static void show_progress(struct viewer *v, struct job *j, uint32_t now) {
	if (v->fit.px)
		return;
	if (!v->shown_progress && now - v->started >= SHOW_AFTER_MS) {
		v->shown_progress = true;
		v->progress_pct = 101;
		fw89_progress_dialog_show(v->s, FW89_ICON_FILE_IMAGE, fw89_tr("pictures.opening"), cancelled);
	}
	pthread_mutex_lock(&j->lock);
	unsigned pct = j->permille / 10;
	pthread_mutex_unlock(&j->lock);
	if (v->shown_progress && pct != v->progress_pct && now - v->progress_at >= PROGRESS_MS) {
		v->progress_pct = pct;
		v->progress_at = now;
		fw89_progress_update(v->s, picture_label(v->path), NULL, pct, NULL);
	}
}

/* The open job: the thumbnail, the fitted copy, an animation's next frame, or a failure. */
static void frame_due(void *ctx) {
	struct viewer *v = ctx;
	v->frame_timer = 0;
	fw89_app_post(v->poll);
}
static void poll_open(struct viewer *v) {
	struct job *j = v->job;
	if (!j)
		return;
	bool done, fresh;
	int err;
	job_news(j, &done, &fresh, &err);
	uint32_t now = fw89_uptime_ms();
	if (!v->have_info) {
		pthread_mutex_lock(&j->lock);
		if (j->have_info) {
			v->info = j->info;
			v->have_info = true;
		}
		pthread_mutex_unlock(&j->lock);
	}
	if (!done && !fresh) {
		show_progress(v, j, now);
		return;
	}
	if (v->shown_progress) {
		v->shown_progress = false;
		fw89_progress_dialog_close(v->s);
	}
	if (!fresh) {
		if (!err)
			return; /* an animation between frames, or at its end */
		job_stop(j);
		v->job = NULL;
		if (err == -EAGAIN || (err == -ENOMEM && !v->retried && cache_clear(v))) {
			/* An animation's prefetch, adopted; or the kept copies make room. */
			v->retried = err == -ENOMEM;
			start_open(v);
			return;
		}
		free_copies(v);
		v->err = err ? err : -EIO;
		v->took = now - v->started;
		v->mem_peak = 0;
		fw89_screen_rebuild(v->s);
		return;
	}
	if ((int32_t)(now - v->due) < 0) {
		if (v->frame_timer <= 0)
			v->frame_timer = fw89_timer_start_once(v->app, v->due - now, frame_due, v);
		if (v->frame_timer > 0)
			return;
	}
	pthread_mutex_lock(&j->lock);
	bool anim = (j->info.animated) && j->info.frame_count > 1;
	bool preview = j->preview, first = !v->fit.px;
	struct copy *c = &v->fit;
	if (anim && !j->preview) {
		/* The thread decodes the next frame into its own; this one is copied. */
		if (!c->px)
			c->px = malloc((size_t)j->w * j->h * 2);
		if (c->px)
			memcpy(c->px, j->frame, (size_t)j->w * j->h * 2);
		j->fresh = false;
		pthread_cond_signal(&j->cond);
	} else {
		free(c->px);
		c->px = job_take(j);
	}
	c->w = j->w;
	c->h = j->h;
	if (!preview && (first || v->fit_temp)) {
		v->info = j->info;
		v->have_info = true;
		v->took = now - v->started;
		v->mem_peak = j->mem_peak;
		if (j->info.is_preview)
			fw89_toast_show(fw89_tr("pictures.preview"), FW89_ICON_WARNING | FW89_ICON_FILL);
	}
	v->due = now + j->delay_ms;
	pthread_mutex_unlock(&j->lock);
	c->r = (struct rect){0, 0, v->info.width, v->info.height};
	if (first)
		v->first = now - v->started;
	bool was_temp = v->fit_temp;
	v->fit_temp = preview;
	if (!c->px) {
		job_stop(j);
		v->job = NULL;
		v->err = -ENOMEM;
		fw89_screen_rebuild(v->s);
		return;
	}
	if (!anim && !preview) {
		job_stop(j);
		v->job = NULL;
	}
	if (v->scale == 0 || was_temp != v->fit_temp || !v->job)
		set_level(v, v->level);
	else
		render(v);
}

static void open_current(struct viewer *v);

static void poll_sharp(struct viewer *v) {
	struct job *j = v->sharp;
	bool done, fresh;
	int err;
	if (!j)
		return;
	job_news(j, &done, &fresh, &err);
	if (!done && !fresh)
		return;
	if (fresh && j->kind == JOB_REFIT) {
		pthread_mutex_lock(&j->lock);
		struct copy c = {.w = j->w, .h = j->h, .r = j->rect};
		c.px = job_take(j);
		bool same = same_file(j->stamp, v->stamp);
		pthread_mutex_unlock(&j->lock);
		job_stop(j);
		v->sharp = NULL;
		if (!same) {
			free(c.px);
			open_current(v); /* another file by now */
			return;
		}
		take_fit(v, c);
		render(v);
		return;
	}
	if (fresh) {
		pthread_mutex_lock(&j->lock);
		free(v->zoom.px);
		v->zoom.w = j->w;
		v->zoom.h = j->h;
		v->zoom.r = j->rect;
		v->sharp_peak = j->mem_peak;
		v->zoom.px = job_take(j);
		pthread_mutex_unlock(&j->lock);
		v->sharp_took = fw89_uptime_ms() - v->sharp_started;
		job_stop(j);
		v->sharp = NULL;
		if (zoomed(v))
			render(v);
		return;
	}
	job_stop(j);
	v->sharp = NULL;
	if (err == -ENOMEM && !v->retried && cache_clear(v)) {
		v->retried = true;
		sharpen(v);
		return;
	}
	if (err && err != -ECANCELED) {
		v->zoom_err = err;
		fw89_toast_show(fw89_tr(err == -ENOMEM ? "pictures.err_memory" : "pictures.err_big"),
		        FW89_ICON_WARNING | FW89_ICON_FILL);
	}
}

static void poll_prefetch(struct viewer *v) {
	struct job *j = v->prefetch;
	bool done, fresh;
	int err;
	if (!j)
		return;
	job_news(j, &done, &fresh, &err);
	if (!done && !fresh)
		return;
	if (fresh) {
		pthread_mutex_lock(&j->lock);
		struct copy c = {.w = j->w, .h = j->h, .r = {0, 0, j->info.width, j->info.height}};
		struct fw89_picture_info info = j->info;
		uint32_t took = j->ms, peak = j->mem_peak;
		c.px = job_take(j);
		pthread_mutex_unlock(&j->lock);
		if (c.px)
			cache_put(v, j->path, j->stamp, &c, &info, took, peak);
	}
	job_stop(j);
	v->prefetch = NULL;
}

static void path_at(const struct viewer *v, unsigned at, char *buf, size_t len) {
	if (snprintf(buf, len, "%s/%s", v->dir, v->names[at]) >= (int)len)
		buf[0] = 0;
}

/* While nothing else is decoding: the next picture's fitted copy, then the one before's. */
static void prefetch(struct viewer *v) {
	if (v->paused || v->job || v->sharp || v->prefetch || v->lister || v->n < 2 || !v->fit.px ||
	        v->fit_temp || animated(v))
		return;
	for (unsigned k = 0; k < 2; k++) {
		unsigned bit = 1u << k, at = (v->at + (k ? v->n - 1 : 1)) % v->n;
		if (v->tried & bit || at == v->at)
			continue;
		v->tried |= bit;
		char path[PATH_MAX_LEN];
		path_at(v, at, path, sizeof(path));
		struct cached *e = path[0] ? cache_fresh(v, path) : NULL;
		if (!path[0] || (e && cache_fits(v, e)))
			continue;
		v->prefetch =
		        job_go(job_start(JOB_PREFETCH, path, (uint32_t)v->vw, (uint32_t)v->vh));
		watch(v);
		return;
	}
}

static void poll(void *ctx) {
	struct viewer *v = ctx;
	if (!v->s) {
		unwatch(v);
		return;
	}
	poll_list(v);
	poll_open(v);
	poll_sharp(v);
	poll_prefetch(v);
	prefetch(v);
	if (!v->job && !v->sharp && !v->prefetch && !v->lister)
		unwatch(v);
}

/* --- Opening ---------------------------------------------------------------------------------- */

/* Leaves the picture shown: its fitted copy is kept unless it is an animation's or temporary. */
static void leave_current(struct viewer *v) {
	fw89_timer_stop(v->frame_timer);
	v->frame_timer = 0;
	job_stop(v->job);
	job_stop(v->sharp);
	v->job = v->sharp = NULL;
	if (v->fit.px && !v->fit_temp && !v->err && !animated(v) && v->path[0])
		cache_put(v, v->path, v->stamp, &v->fit, &v->info, v->took, v->mem_peak);
	free_copies(v);
	if (v->shown_progress)
		fw89_progress_dialog_close(v->s);
	v->shown_progress = false;
}

static void open_current(struct viewer *v) {
	char path[PATH_MAX_LEN] = "";
	if (v->n)
		path_at(v, v->at, path, sizeof(path));
	/* Taken out before the picture left is kept, which could drop it. */
	struct cached e = {0};
	struct cached *in = path[0] ? cache_fresh(v, path) : NULL;
	if (in) {
		e = *in;
		memset(in, 0, sizeof(*in));
	}
	leave_current(v);
	if (v->n)
		snprintf(v->path, sizeof(v->path), "%s", path);
	v->reopen = false;
	v->err = v->n && !path[0] ? -ENAMETOOLONG : 0;
	v->zoom_err = 0;
	v->fit_temp = v->cached = v->retried = false;
	v->turns = 0;
	v->level = 0;
	v->scale = 0;
	v->have_info = false;
	v->first = v->took = v->mem_peak = v->sharp_took = 0;
	memset(&v->info, 0, sizeof(v->info));
	v->started = fw89_uptime_ms();
	v->due = v->started;
	struct job *p = v->prefetch;
	if (e.c.px) {
		v->fit = e.c;
		v->stamp = e.stamp;
		v->info = e.info;
		v->have_info = true;
		v->took = e.took;
		v->mem_peak = e.peak;
		v->cached = true;
	} else if (!v->err && p && !strcmp(p->path, v->path) &&
	           same_file(p->stamp, stamp_of(v->path))) {
		/* The neighbour being decoded is this picture: it is the open job now. */
		pthread_mutex_lock(&p->lock);
		p->kind = JOB_OPEN;
		pthread_mutex_unlock(&p->lock);
		v->job = p;
		v->stamp = p->stamp;
		v->prefetch = NULL;
		watch(v);
	} else if (!v->err) {
		start_open(v);
	}
	if (v->prefetch)
		stop_prefetch(v);
	v->tried = 0;
	fw89_app_set_switcher_name(v->app, picture_label(v->path));
	fw89_screen_rebuild(v->s);
	prefetch(v);
}

static void free_names(struct viewer *v) {
	for (unsigned i = 0; i < v->n; i++)
		free(v->names[i]);
	free(v->names);
	v->names = NULL;
	v->n = v->at = 0;
}

/* The folder: path alone at once, the folder's pictures once listed. */
static void load_folder(struct viewer *v, const char *path) {
	free_names(v);
	lister_stop(v->lister);
	v->lister = NULL;
	size_t pl = fw89_path_parent_length(path);
	snprintf(v->dir, sizeof(v->dir), "%.*s", (int)pl, path);
	v->names = malloc(sizeof(*v->names));
	if (v->names && (v->names[0] = strdup(fw89_path_file_name(path))) != NULL)
		v->n = 1;
	struct lister *l = calloc(1, sizeof(*l));
	if (!l)
		return;
	atomic_init(&l->notify, 0);
	atomic_init(&l->refs, 2);
	atomic_init(&l->cancel, false);
	atomic_init(&l->done, false);
	snprintf(l->dir, sizeof(l->dir), "%s", v->dir);
	snprintf(l->self, sizeof(l->self), "%s", fw89_path_file_name(path));
	if (!spawn(lister_run, l, LIST_PRIORITY)) {
		free(l);
		return;
	}
	v->lister = l;
}

/* Gallery's pictures: "AT\n" and a path per line. The one at AT goes to path. */
static bool load_list(struct viewer *v, const char *list, char *path, size_t len) {
	char *end;
	unsigned long at = strtoul(list, &end, 10);
	unsigned n = 0;
	for (const char *p = end; (p = strchr(p, '\n')); p++)
		n++;
	char **names = at < n ? calloc(n, sizeof(*names)) : NULL;
	free_names(v);
	lister_stop(v->lister);
	v->lister = NULL;
	v->dir[0] = '\0';
	if (!names)
		return false;
	v->names = names;
	for (const char *p = end; *p == '\n' && p[1] == '/'; v->n++) {
		p += 2; /* path_at puts the slash back */
		size_t k = strcspn(p, "\n");
		if (!(names[v->n] = strndup(p, k)))
			break;
		p += k;
	}
	v->at = (unsigned)at;
	if (v->n != n) {
		free_names(v);
		return false;
	}
	path_at(v, v->at, path, len);
	return true;
}

static void step(struct viewer *v, int by) {
	if (v->n < 2)
		return;
	v->at = (v->at + v->n + (unsigned)(by > 0 ? 1 : v->n - 1)) % v->n;
	open_current(v);
}

static void rotate(struct viewer *v) {
	uint32_t ow, oh;
	oriented(v, v->info.width, v->info.height, &ow, &oh);
	v->turns = (v->turns + 1) & 3;
	if (!v->fit.px)
		return;
	/* What was in the middle of the view stays there. */
	int32_t cx = v->cx;
	v->cx = (int32_t)((float)oh * v->scale + 0.5f) - v->cy;
	v->cy = cx;
	set_level(v, same_scale(v));
}

/* --- Info ------------------------------------------------------------------------------------- */

#define INFO_ROWS 6

struct info {
	unsigned n;
	const char *label[INFO_ROWS];
	char value[INFO_ROWS][128];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct info *in = fw89_screen_data(s);
	r->label = fw89_tr(in->label[i]);
	r->second_line = in->value[i];
	r->second_line_large = true;
	r->second_line_scrolls = true;
}

static void info_build(fw89_screen *s) {
	struct info *in = fw89_screen_data(s);
	fw89_screen_set_title(s, fw89_tr("pictures.info_title"));
	fw89_screen_set_list(s, in->n, FW89_ROW_DOUBLE, info_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_destroy(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v && v->info_s == s)
		v->info_s = NULL;
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition info_def = {
        .id = "picture-info", .build = info_build, .destroy = info_destroy};

static void info_add(struct info *in, const char *label, const char *value) {
	in->label[in->n] = label;
	snprintf(in->value[in->n], sizeof(in->value[0]), "%s", value);
	in->n++;
}

static void push_info(struct viewer *v) {
	struct info *in = calloc(1, sizeof(*in));
	if (!in)
		return;
	char a[64], b[64];
	info_add(in, "pictures.name_label", fw89_path_file_name(v->path));
	struct fw89_picture_info pi = v->info;
	if (v->have_info || fw89_picture_get_info(v->path, &pi) == 0) {
		const struct {
			bool flag;
			const char *key;
		} kinds[] = {{pi.progressive, "pictures.kind_progressive"},
		        {pi.interlaced, "pictures.kind_interlaced"},
		        {pi.animated, "pictures.kind_animated"}};
		size_t o = (size_t)snprintf(a, sizeof(a), "%s", fw89_picture_format_name(pi.format));
		for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
			if (kinds[i].flag && o < sizeof(a))
				o += (size_t)snprintf(a + o, sizeof(a) - o, ", %s", fw89_tr(kinds[i].key));
		if (pi.format == FW89_PICTURE_WEBP && o < sizeof(a))
			snprintf(a + o, sizeof(a) - o, ", %s",
			        fw89_tr(pi.lossless ? "pictures.kind_lossless"
			                                                 : "pictures.kind_lossy"));
		info_add(in, "pictures.format", a);
		char w[12], h[12], wh[48];
		snprintf(w, sizeof(w), "%u", (unsigned)pi.width);
		snprintf(h, sizeof(h), "%u", (unsigned)pi.height);
		subst(wh, sizeof(wh), "pictures.pixels_value", "w", w);
		const char *at = strstr(wh, "{h}");
		if (at)
			snprintf(b, sizeof(b), "%.*s%s%s", (int)(at - wh), wh, h, at + 3);
		else
			snprintf(b, sizeof(b), "%s", wh);
		info_add(in, "pictures.pixels", b);
		if (pi.frame_count > 1) {
			snprintf(a, sizeof(a), "%u", pi.frame_count);
			info_add(in, "pictures.frames", a);
		}
		if (pi.is_preview)
			info_add(in, "pictures.shown", fw89_tr("pictures.shown_preview"));
	}
	struct stat st;
	if (stat(v->path, &st) == 0) {
		fw89_format_size(a, sizeof(a), (uint64_t)st.st_size);
		info_add(in, "pictures.file_size", a);
		if (st.st_mtime > 0) {
			struct fw89_date_time t = {0};
			fw89_local_time_from_unix((uint32_t)st.st_mtime, &t);
			snprintf(
			        a, sizeof(a), "%02d.%02d.%04d %02d:%02d", t.day, t.month, t.year, t.hour, t.minute);
			info_add(in, "pictures.modified", a);
		}
	}
	if (!(v->info_s = fw89_screen_push(v->app, &info_def, in)))
		free(in);
}

/* --- The screen ------------------------------------------------------------------------------- */

static void layout(struct viewer *v) {
	int w = fw89_theme_size(FW89_SIZE_SCREEN_W), h = fw89_theme_size(FW89_SIZE_SCREEN_H);
	if (!v->full)
		h -= fw89_theme_size(FW89_SIZE_STATUS_BAR_HEIGHT) + fw89_theme_size(FW89_SIZE_TITLE_HEIGHT) +
		     fw89_theme_size(FW89_SIZE_SOFTKEY_BAR_HEIGHT);
	if (w > MAX_VIEW)
		w = MAX_VIEW;
	if (w == v->vw && h == v->vh && v->view)
		return;
	uint16_t *view = malloc((size_t)w * h * 2);
	if (!view)
		return;
	free(v->view);
	v->view = view;
	v->vw = w;
	v->vh = h;
}

static void view_build(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	v->s = s; /* built first inside fw89_screen_push */
	v->building = true;
	v->has_img = false;
	layout(v);
	fw89_screen_set_layout(s, v->full ? FW89_SCREEN_LAYOUT_FULL_SCREEN : FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_title_data(s, picture_label(v->path));
	v->centre = centre_icon(v);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), v->centre, fw89_tr("ui.back"));
	if (v->err && v->err != -ECANCELED) {
		char why[96];
		error_text(v, why, sizeof(why));
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING, fw89_tr("pictures.cant_open"), why);
		update_bars(v);
	} else if (v->err == -ECANCELED || !v->view) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE_IMAGE, fw89_path_file_name(v->path), "");
		update_bars(v);
	} else {
		fw89_element root = fw89_screen_set_panel(s, FW89_GAP_0);
		v->img = fw89_panel_add_image(s, root, 0, v->view, v->vw, v->vh, v->vw);
		v->has_img = true;
		/* The view may have changed size (full screen): the levels with it. */
		if (v->fit.px)
			set_level(v, same_scale(v));
		else
			render(v);
		update_bars(v);
	}
	v->building = false;
}

static void toggle_full(struct viewer *v) {
	v->full = !v->full;
	stop_prefetch(v); /* for the view there was */
	fw89_screen_rebuild(v->s);
	prefetch(v);
}

static void zoom_by(struct viewer *v, int by) {
	if (!can_zoom(v))
		return;
	float l[MAX_LEVELS];
	unsigned centre, n = levels(v, l, &centre);
	if (by > 0 && v->level + 1 < n)
		set_level(v, v->level + 1);
	else if (by < 0 && v->level > 0)
		set_level(v, v->level - 1);
}

/* Centre: from Fit to 1:1 (2:1 for a picture that fits), from any zoom back to Fit. */
static void zoom_toggle(struct viewer *v) {
	if (!can_zoom(v))
		return;
	float l[MAX_LEVELS];
	unsigned centre;
	levels(v, l, &centre);
	set_level(v, zoomed(v) ? 0 : centre);
}

static void set_wallpaper(struct viewer *v) {
	if (fw89_wallpaper_set(v->path))
		fw89_error_show(fw89_tr("pictures.cant_wallpaper"));
	else
		fw89_toast_show(fw89_tr("pictures.wallpaper_set"), FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
}

/* The next picture takes the place of the one deleted. */
static void delete_shown(fw89_screen *s, const char *path) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (strcmp(path, v->path)) { /* another one was opened meanwhile */
		file_delete(path);
		return;
	}
	leave_current(v);
	if (file_delete(path)) {
		if (v->n < 2) {
			fw89_screen_pop(s);
			return;
		}
		free(v->names[v->at]);
		v->n--;
		memmove(v->names + v->at, v->names + v->at + 1, (v->n - v->at) * sizeof(*v->names));
		v->at %= v->n;
	}
	open_current(v);
}

static const char *const option_keys[OWN_OPTIONS] = {[FULL_SCREEN] = "pictures.full_screen",
        [ZOOM_IN] = "pictures.zoom_in", [ZOOM_OUT] = "pictures.zoom_out",
        [ROTATE] = "pictures.rotate", [INFO] = "pictures.info", [WALLPAPER] = "pictures.wallpaper"};

static void option_chosen(fw89_screen *s, int i) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	switch (i < 0 ? i : v->offered[i]) {
		case FULL_SCREEN:
			toggle_full(v);
			break;
		case ZOOM_IN:
			zoom_by(v, 1);
			break;
		case ZOOM_OUT:
			zoom_by(v, -1);
			break;
		case ROTATE:
			rotate(v);
			break;
		case INFO:
			push_info(v);
			break;
		case WALLPAPER:
			set_wallpaper(v);
			break;
		case OWN_OPTIONS + FILE_SEND:
			file_send(v->path);
			break;
		case OWN_OPTIONS + FILE_SHOW:
			file_show(v->path);
			break;
		case OWN_OPTIONS + FILE_DELETE:
			file_ask_delete(s, v->path, delete_shown);
			break;
		default:
			break;
	}
}

static void options(struct viewer *v) {
	const char *items[OPTIONS];
	unsigned n = 0;
	for (unsigned i = 0; i < OWN_OPTIONS; i++) {
		if (v->err && i != INFO)
			continue;
		items[n] = fw89_tr(option_keys[i]);
		v->offered[n++] = (uint8_t)i;
	}
	for (unsigned a = 0; a < FILE_ACTIONS && !store_preview(v->path); a++) {
		/* A listing under way may still bring the file back. */
		if (!file_action_offered(a) || (a == FILE_DELETE && v->lister))
			continue;
		items[n] = file_action_label(a);
		v->offered[n++] = (uint8_t)(OWN_OPTIONS + a);
	}
	fw89_sheet(v->s, fw89_tr("ui.options"), items, n, 0, option_chosen);
}

static void pan(struct viewer *v, int dx, int dy) {
	v->cx += dx * v->vw / 4;
	v->cy += dy * v->vh / 4;
	clamp_centre(v);
	sharpen(v);
	render(v);
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	bool press = k->type == FW89_KEY_PRESS;
	int dx = 0, dy = 0;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (press)
				options(v);
			return true;
		case FW89_KEY_ROLE_CENTER:
			if (press && v->err == -ECANCELED)
				open_current(v);
			else if (press)
				zoom_toggle(v);
			return true;
		case FW89_KEY_ROLE_LEFT:
		case FW89_KEY_ROLE_RIGHT:
		case FW89_KEY_ROLE_UP:
		case FW89_KEY_ROLE_DOWN: {
			bool vertical = k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN;
			int by = k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_UP ? -1 : 1;
			if (zoomed(v))
				pan(v, vertical ? 0 : by, vertical ? by : 0);
			else if (press)
				step(v, by);
			return true;
		}
		default:
			break;
	}
	switch (k->code) {
		case FW89_KEY_CODE_2:
			dy = -1;
			break;
		case FW89_KEY_CODE_8:
			dy = 1;
			break;
		case FW89_KEY_CODE_4:
			dx = -1;
			break;
		case FW89_KEY_CODE_6:
			dx = 1;
			break;
		default:
			break;
	}
	if (dx || dy) {
		if (zoomed(v))
			pan(v, dx, dy);
		return true;
	}
	if (!press)
		return false;
	switch (k->code) {
		case FW89_KEY_CODE_7:
			zoom_by(v, 1);
			return true;
		case FW89_KEY_CODE_STAR:
			zoom_by(v, -1);
			return true;
		case FW89_KEY_CODE_0:
			rotate(v);
			return true;
		case FW89_KEY_CODE_1:
			step(v, -1);
			return true;
		case FW89_KEY_CODE_3:
			step(v, 1);
			return true;
		case FW89_KEY_CODE_5:
			push_info(v);
			return true;
		case FW89_KEY_CODE_HASH:
		case FW89_KEY_CODE_9:
			toggle_full(v);
			return true;
		default:
			return false;
	}
}

static const char *view_where(fw89_screen *s) {
	return fw89_path_file_name(viewer_of(fw89_screen_app(s))->path);
}

static void view_destroy(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v->s == s)
		v->s = NULL;
}

static const struct fw89_screen_definition view_def = {.id = "picture",
        .build = view_build,
        .key = view_key,
        .destroy = view_destroy,
        .switcher_subtitle = view_where};

/* --- The app ---------------------------------------------------------------------------------- */

static int pictures_create(fw89_app *app) {
	struct viewer *v = calloc(1, sizeof(*v));
	if (!v)
		return -ENOMEM;
	v->app = app;
	fw89_app_set_data(app, v);
	v->s = fw89_screen_push(app, &view_def, NULL);
	return v->s ? 0 : -ENOMEM;
}

static void pictures_open(fw89_app *app, const char *arg) {
	struct viewer *v = viewer_of(app);
	bool list = arg && !strncmp(arg, "list:", 5);
	if (!arg || (arg[0] != '/' && !list) || !v->s)
		return;
	/* Back to the picture's own screen if Info is on top. */
	if (v->info_s)
		fw89_screen_pop(v->info_s);
	leave_current(v);
	if (store_preview(arg) || store_preview(v->path))
		v->full = store_preview(arg);
	if (!list) {
		load_folder(v, arg);
		snprintf(v->path, sizeof(v->path), "%s", arg);
	} else if (!load_list(v, arg + 5, v->path, sizeof(v->path))) {
		fw89_error_show(fw89_tr("gallery.open_failed")); /* the one before stays */
	}
	open_current(v);
	watch(v);
}

static void pictures_destroy(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	if (!v)
		return;
	job_stop(v->job);
	job_stop(v->sharp);
	job_stop(v->prefetch);
	lister_stop(v->lister);
	unwatch(v);
	free_copies(v);
	cache_clear(v);
	free_names(v);
	free(v->view);
	free(v);
}

static void pictures_pause(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	v->paused = true;
	unwatch(v);
	/* The threads have the picture's file open, an animation's for as long as it shows: a card
	   couldn't go to a PC. */
	v->reopen = v->reopen || v->job;
	job_stop(v->job);
	job_stop(v->sharp);
	v->job = v->sharp = NULL;
	stop_prefetch(v);
}

static void pictures_resume(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	v->paused = false;
	bool same = same_file(v->stamp, stamp_of(v->path));
	if (v->reopen && !same) {
		open_current(v);
	} else if (v->reopen) {
		v->reopen = false;
		start_open(v);
	} else if (same) {
		sharpen(v);
	}
	watch(v);
	prefetch(v);
}

/* fw89 pictures open PATH: as Files opens it. fw89 pictures idle: 1 while a thread of the viewer's
   decodes or lists, else 0. fw89 pictures state: what the viewer shows; ms the
   fitted copy's time from opening (first: to the first copy shown, a thumbnail perhaps), peak its
   decode's heap peak (bytes); sharp the sharper copy's size, time from the zoom and peak; render
   the last drawing's ms; cached: shown from the kept copies; kept: the copies kept. */
static int pictures_command(fw89_app *app, int argc, char *argv[]) {
	struct viewer *v = viewer_of(app);
	if (argc == 2 && !strcmp(argv[0], "open")) {
		pictures_open(app, argv[1]);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "idle"))
		return v->job || v->sharp || v->prefetch || v->lister ? 1 : 0;
	/* An animation keeps its decoder alive after the first frame is on screen. */
	if (argc == 1 && !strcmp(argv[0], "visible"))
		return v->has_img && v->fit.px ? 0 : 1;
	if (argc == 1 && !strcmp(argv[0], "state")) {
		unsigned kept = 0;
		for (unsigned i = 0; i < CACHE_N; i++)
			kept += v->cache[i].c.px != NULL;
		printf("pictures: %s %u/%u %s %ux%u copy %ux%u zoom %u%% turns %u err %d%s ms %u peak "
		       "%u first %u sharp %ux%u ms %u peak %u render %u kept %u full %d%s%s\n",
		        fw89_path_file_name(v->path), v->n ? v->at + 1 : 0, v->n,
		        fw89_picture_format_name(v->info.format), (unsigned)v->info.width, (unsigned)v->info.height,
		        (unsigned)v->fit.w, (unsigned)v->fit.h, (unsigned)(v->scale * 100 + 0.5f),
		        total_turns(v), v->err, v->info.is_preview ? " preview" : "",
		        (unsigned)v->took, (unsigned)v->mem_peak, (unsigned)v->first, (unsigned)v->zoom.w,
		        (unsigned)v->zoom.h, (unsigned)v->sharp_took, (unsigned)v->sharp_peak,
		        (unsigned)v->render_ms, kept, v->full, v->cached ? " cached" : "",
		        v->job || v->sharp || v->lister ? " busy" : "");
		return 0;
	}
	return -1;
}

const struct fw89_app_definition fw89_app_pictures = {.id = "pictures",
        .name = "pictures.name",
        .status_line = "pictures.status",
        .icon = FW89_ICON_IMAGE,
        .create = pictures_create,
        .resume = pictures_resume,
        .pause = pictures_pause,
        .destroy = pictures_destroy,
        .open = pictures_open,
        .hidden_in_menu = true,
        .console_command = pictures_command};
