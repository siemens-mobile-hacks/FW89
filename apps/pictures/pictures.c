/* SPDX-License-Identifier: MIT */
/*
 * Pictures: the viewer Files opens pictures in (doc/ui/README.md, "Pictures"). One screen, the
 * picture between the bars or full screen, and its Info screen. Pictures are decoded on a thread
 * of their own (fw89/picture.h): first a copy that fits the screen, then, when zoomed in past
 * it, one of up to ZOOM_PIXELS at most. An animation's thread keeps decoding the next frame
 * while the screen shows one.
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <fw89/fw89.h>

#define PATH_MAX_LEN  256
#define ZOOM_PIXELS   (1024u * 1024u)
#define POLL_MS       40
#define SHOW_AFTER_MS 300 /* the progress dialog, for decodes that take longer */
#define STACK_SIZE    (64 * 1024)
#define BG_RGB        0xFFFFFF /* under transparent pixels */

/* --- The decoding thread ---------------------------------------------------------------------- */

/* Shared by the screen and the thread; the last of the two to let go frees it. */
struct job {
	atomic_int refs;
	atomic_bool cancel;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	char path[PATH_MAX_LEN];
	uint32_t box;
	/* Under lock. */
	bool done, fresh;
	int err;
	unsigned permille;
	struct fw89_picture_info info;
	uint16_t *frame; /* w x h: the newest frame */
	uint32_t w, h, delay_ms, mem_peak;
};

static void job_put(struct job *j) {
	if (atomic_fetch_sub(&j->refs, 1) != 1)
		return;
	pthread_mutex_destroy(&j->lock);
	pthread_cond_destroy(&j->cond);
	free(j->frame);
	free(j);
}

static bool job_progress(void *ctx, unsigned permille) {
	struct job *j = ctx;
	pthread_mutex_lock(&j->lock);
	j->permille = permille;
	pthread_mutex_unlock(&j->lock);
	return !atomic_load(&j->cancel);
}

/* Hands a frame over; for an animation, waits until the screen has taken the one before. */
static bool job_hand(struct job *j, const struct fw89_picture *p) {
	pthread_mutex_lock(&j->lock);
	while (j->fresh && !atomic_load(&j->cancel))
		pthread_cond_wait(&j->cond, &j->lock);
	bool go = !atomic_load(&j->cancel);
	if (go) {
		memcpy(j->frame, p->px, (size_t)p->w * p->h * 2);
		j->delay_ms = p->delay_ms;
		j->fresh = true;
	}
	pthread_mutex_unlock(&j->lock);
	return go;
}

static void *job_run(void *arg) {
	struct job *j = arg;
	struct fw89_picture_opts o = {
	        .max_w = j->box, .max_h = j->box, .bg = BG_RGB, .progress = job_progress, .ctx = j};
	struct fw89_picture *p = NULL;
	int err = fw89_picture_open(j->path, &o, &p);
	uint16_t *frame = err ? NULL : malloc((size_t)p->w * p->h * 2);
	if (!err && !frame)
		err = -ENOMEM;
	pthread_mutex_lock(&j->lock);
	j->err = err;
	if (!err) {
		j->info = p->info;
		j->w = p->w;
		j->h = p->h;
		j->mem_peak = p->mem_peak;
		j->frame = frame;
	}
	pthread_mutex_unlock(&j->lock);
	bool go = !err && job_hand(j, p);
	pthread_mutex_lock(&j->lock);
	j->done = true;
	pthread_mutex_unlock(&j->lock);
	if (go && (p->info.flags & FW89_PICTURE_ANIMATED) && p->info.frames > 1)
		while (fw89_picture_next(p) == 0 && job_hand(j, p))
			;
	fw89_picture_close(p);
	job_put(j);
	return NULL;
}

static struct job *job_start(const char *path, uint32_t box) {
	struct job *j = calloc(1, sizeof(*j));
	if (!j)
		return NULL;
	snprintf(j->path, sizeof(j->path), "%s", path);
	j->box = box;
	atomic_init(&j->refs, 2);
	atomic_init(&j->cancel, false);
	pthread_mutex_init(&j->lock, NULL);
	pthread_cond_init(&j->cond, NULL);
	pthread_attr_t attr;
	pthread_t t;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int r = pthread_create(&t, &attr, job_run, j);
	pthread_attr_destroy(&attr);
	if (r) {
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

/* --- The viewer ------------------------------------------------------------------------------- */

struct copy {
	uint16_t *px;
	uint32_t w, h; /* a copy of the picture of w x h; info.w x info.h at scale 1 */
};

struct viewer {
	fw89_app *app;
	fw89_screen *s;
	fw89_el img;
	fw89_screen *info_s; /* the Info screen while it is open */
	uint16_t *view;
	int vw, vh;
	bool full, building, has_img, paused; /* has_img: img is on the screen */
	char pill[24];                        /* the title's pill: "2/5", or the zoom */
	fw89_timer *poll;
	/* The folder: its pictures, by name. */
	char dir[PATH_MAX_LEN];
	char **names;
	unsigned n, at;
	char path[PATH_MAX_LEN];
	/* The picture. */
	struct job *job;
	bool job_zoom, shown_progress;
	uint32_t started, due;
	uint32_t took, mem_peak; /* the fit copy's decode: ms, heap at its peak */
	int err;
	bool have_info;
	int zoom_err; /* the zoom copy could not be decoded */
	struct fw89_picture_info info;
	struct copy fit, zoom; /* an animation has one copy only: fit */
	unsigned turns;        /* the user's quarter turns, clockwise */
	unsigned level;        /* 0: fit */
	float scale;           /* of the original, on the screen */
	int32_t cx, cy;        /* the view's centre on the turned, scaled picture */
};

static struct viewer *viewer_of(fw89_app *app) {
	return fw89_app_data(app);
}

static unsigned total_turns(const struct viewer *v) {
	return (v->info.turns + v->turns) & 3;
}

static void oriented(const struct viewer *v, uint32_t w, uint32_t h, uint32_t *ow, uint32_t *oh) {
	bool odd = total_turns(v) & 1;
	*ow = odd ? h : w;
	*oh = odd ? w : h;
}

/* The square root, for 0 < x <= 1 (no libm). */
static float root(float x) {
	float r = 1;
	for (int i = 0; i < 24; i++)
		r = (r + x / r) / 2;
	return r;
}

static float fit_scale(const struct viewer *v) {
	uint32_t ow, oh;
	oriented(v, v->info.w, v->info.h, &ow, &oh);
	float s = (float)v->vw / (float)ow, t = (float)v->vh / (float)oh;
	s = s < t ? s : t;
	return s < 1 ? s : 1;
}

/* The zoom levels: fit, one pixel of the zoom copy (the picture's own, unless it is large), and
   twice that; without those that are no larger than the level before. */
static unsigned levels(const struct viewer *v, float *out) {
	float px = (float)v->info.w * (float)v->info.h, one = 1;
	if (px > ZOOM_PIXELS)
		one = root((float)ZOOM_PIXELS / px);
	float cand[3] = {fit_scale(v), one, 2 * one};
	unsigned n = 0;
	for (unsigned i = 0; i < 3; i++)
		if (!n || cand[i] > out[n - 1] * 1.1f)
			out[n++] = cand[i];
	return n;
}

static bool animated(const struct viewer *v) {
	return (v->info.flags & FW89_PICTURE_ANIMATED) && v->info.frames > 1;
}

static bool zoomed(const struct viewer *v) {
	return v->level > 0;
}

/* The box a copy is decoded into: the screen's longer side, which fits it in either turn. */
static uint32_t fit_box(const struct viewer *v) {
	return (uint32_t)(v->vw > v->vh ? v->vw : v->vh);
}

static uint32_t zoom_box(const struct viewer *v) {
	float px = (float)v->info.w * (float)v->info.h;
	uint32_t side = v->info.w > v->info.h ? v->info.w : v->info.h;
	if (px > ZOOM_PIXELS)
		side = (uint32_t)((float)side * root((float)ZOOM_PIXELS / px));
	return side;
}

/* Draws the picture into the view: each screen pixel the mean of the copy's pixels under it. */
static void render(struct viewer *v) {
	if (!v->has_img || !v->view || !v->s)
		return;
	uint16_t bg = 0;
	for (int i = 0; i < v->vw * v->vh; i++)
		v->view[i] = bg;
	const struct copy *c = &v->fit;
	if (zoomed(v) && v->zoom.px && v->zoom.w > v->fit.w)
		c = &v->zoom;
	if (!c->px) {
		fw89_el_refresh(v->s, v->img);
		return;
	}
	unsigned t = total_turns(v);
	uint32_t ow, oh, cw, ch;
	oriented(v, v->info.w, v->info.h, &ow, &oh);
	oriented(v, c->w, c->h, &cw, &ch);
	int32_t dw = (int32_t)((float)ow * v->scale + 0.5f),
	        dh = (int32_t)((float)oh * v->scale + 0.5f);
	if (dw < 1)
		dw = 1;
	if (dh < 1)
		dh = 1;
	/* The part of the scaled picture on the screen, and where. */
	int32_t x0 = 0, y0 = 0, left = 0, top = 0;
	if (dw <= v->vw)
		x0 = (v->vw - dw) / 2;
	else
		left = v->cx - v->vw / 2;
	if (dh <= v->vh)
		y0 = (v->vh - dh) / 2;
	else
		top = v->cy - v->vh / 2;
	int32_t n_x = dw < v->vw ? dw : v->vw, n_y = dh < v->vh ? dh : v->vh;
	for (int32_t y = 0; y < n_y; y++) {
		uint32_t v0 = (uint32_t)((uint64_t)(top + y) * ch / (uint32_t)dh);
		uint32_t v1 = (uint32_t)((uint64_t)(top + y + 1) * ch / (uint32_t)dh);
		if (v1 <= v0)
			v1 = v0 + 1;
		uint16_t *o = v->view + (size_t)(y0 + y) * v->vw + x0;
		for (int32_t x = 0; x < n_x; x++) {
			uint32_t u0 = (uint32_t)((uint64_t)(left + x) * cw / (uint32_t)dw);
			uint32_t u1 = (uint32_t)((uint64_t)(left + x + 1) * cw / (uint32_t)dw);
			if (u1 <= u0)
				u1 = u0 + 1;
			uint32_t r = 0, g = 0, b = 0, k = 0;
			for (uint32_t vv = v0; vv < v1 && vv < ch; vv++)
				for (uint32_t uu = u0; uu < u1 && uu < cw; uu++) {
					uint32_t sx = t == 0   ? uu
					              : t == 1 ? vv
					              : t == 2 ? c->w - 1 - uu
					                       : c->w - 1 - vv;
					uint32_t sy = t == 0   ? vv
					              : t == 1 ? c->h - 1 - uu
					              : t == 2 ? c->h - 1 - vv
					                       : uu;
					uint16_t p = c->px[(size_t)sy * c->w + sx];
					r += p >> 11;
					g += p >> 5 & 63;
					b += p & 31;
					k++;
				}
			o[x] = k ? (uint16_t)((r + k / 2) / k << 11 | (g + k / 2) / k << 5 | (b + k / 2) / k)
			         : bg;
		}
	}
	fw89_el_refresh(v->s, v->img);
}

/* Keeps the view's centre on the picture after a zoom, a turn or a pan. */
static void clamp_centre(struct viewer *v) {
	uint32_t ow, oh;
	oriented(v, v->info.w, v->info.h, &ow, &oh);
	int32_t dw = (int32_t)((float)ow * v->scale + 0.5f),
	        dh = (int32_t)((float)oh * v->scale + 0.5f);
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

/* The pill is the screen's: a new one outside its build rebuilds it. */
static void update_pill(struct viewer *v) {
	char pill[sizeof(v->pill)] = "";
	if (zoomed(v) && v->fit.px)
		snprintf(pill, sizeof(pill), "%u%%", (unsigned)(v->scale * 100 + 0.5f));
	else if (v->n > 1)
		snprintf(pill, sizeof(pill), "%u/%u", v->at + 1, v->n);
	if (v->building) {
		memcpy(v->pill, pill, sizeof(pill));
		fw89_title_pill(v->s, pill);
	} else if (strcmp(pill, v->pill) && v->s) {
		fw89_screen_rebuild(v->s);
	}
}

static void poll(void *ctx);

/* The job is polled while there is one and the app is in front: an animation's thread waits
   for the screen to take each frame, so it stops with the timer. */
static void watch(struct viewer *v) {
	if (v->job && !v->poll && !v->paused)
		v->poll = fw89_timer_start(v->app, POLL_MS, true, poll, v);
}

static void unwatch(struct viewer *v) {
	fw89_timer_stop(v->poll);
	v->poll = NULL;
}

static void set_level(struct viewer *v, unsigned level) {
	float l[3];
	unsigned n = levels(v, l);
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
	/* Past the fit copy: the zoom copy, decoded now unless it is there, on its way or failed
	   (then the fit copy is enlarged). */
	float fit_copy = (float)v->fit.w / (float)v->info.w;
	if (!animated(v) && v->scale > fit_copy * 1.01f && !v->zoom.px && !v->job && !v->zoom_err &&
	        v->err == 0) {
		v->job = job_start(v->path, zoom_box(v));
		watch(v);
		v->job_zoom = true;
		v->started = fw89_ms();
		v->shown_progress = false;
	}
	update_pill(v);
	render(v);
}

static void free_copies(struct viewer *v) {
	free(v->fit.px);
	free(v->zoom.px);
	memset(&v->fit, 0, sizeof(v->fit));
	memset(&v->zoom, 0, sizeof(v->zoom));
}

static void cancelled(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	v->shown_progress = false;
	job_stop(v->job);
	v->job = NULL;
	if (!v->fit.px) {
		v->err = -ECANCELED;
		fw89_screen_rebuild(s);
	} else {
		set_level(v, 0);
	}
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

/* The job's news, on the UI thread: the first frame (a copy), an animation's next one, or the
   end of a failed decode. */
static void poll(void *ctx) {
	struct viewer *v = ctx;
	struct job *j = v->job;
	if (!j || !v->s) {
		unwatch(v);
		return;
	}
	pthread_mutex_lock(&j->lock);
	bool done = j->done, fresh = j->fresh;
	int err = j->err;
	unsigned pm = j->permille;
	pthread_mutex_unlock(&j->lock);
	uint32_t now = fw89_ms();
	if (!done && !fresh) {
		if (!v->shown_progress && now - v->started >= SHOW_AFTER_MS) {
			v->shown_progress = true;
			fw89_progress_show(v->s, FW89_ICON_FILE_IMAGE, fw89_tr("pictures.opening"), cancelled);
		}
		if (v->shown_progress)
			fw89_progress_update(v->s, fw89_path_name(v->path), NULL, pm / 10, NULL);
		return;
	}
	if (v->shown_progress) {
		v->shown_progress = false;
		fw89_progress_close(v->s);
	}
	if (err) {
		job_stop(j);
		v->job = NULL;
		if (v->job_zoom) {
			v->zoom_err = err;
			fw89_toast(fw89_tr(err == -ENOMEM ? "pictures.err_memory" : "pictures.err_big"),
			        FW89_ICON_WARNING | FW89_ICON_FILL);
			render(v);
			return;
		}
		v->err = err;
		v->took = now - v->started;
		v->mem_peak = 0;
		fw89_screen_rebuild(v->s);
		return;
	}
	if (!fresh || (int32_t)(now - v->due) < 0)
		return;
	struct copy *c = v->job_zoom ? &v->zoom : &v->fit;
	pthread_mutex_lock(&j->lock);
	bool anim = (j->info.flags & FW89_PICTURE_ANIMATED) && j->info.frames > 1;
	if (!c->px) {
		/* A still's frame is taken over; an animation's is copied, the thread decodes the next
		   one into it. */
		if (anim) {
			c->px = malloc((size_t)j->w * j->h * 2);
		} else {
			c->px = j->frame;
			j->frame = NULL;
		}
		c->w = j->w;
		c->h = j->h;
		if (!v->job_zoom) {
			v->info = j->info;
			v->have_info = true;
			v->took = now - v->started;
			v->mem_peak = j->mem_peak;
			if (j->info.flags & FW89_PICTURE_PREVIEW)
				fw89_toast(fw89_tr("pictures.preview"), FW89_ICON_WARNING | FW89_ICON_FILL);
		}
	}
	if (c->px && anim)
		memcpy(c->px, j->frame, (size_t)c->w * c->h * 2);
	v->due = now + j->delay_ms;
	j->fresh = false;
	pthread_cond_signal(&j->cond);
	pthread_mutex_unlock(&j->lock);
	if (!c->px) {
		job_stop(j);
		v->job = NULL;
		if (!v->fit.px) {
			v->err = -ENOMEM;
			fw89_screen_rebuild(v->s);
		}
		return;
	}
	if (!anim) {
		job_stop(j);
		v->job = NULL;
	}
	if (!v->job_zoom && v->scale == 0)
		set_level(v, 0);
	else
		render(v);
	update_pill(v);
}

static void open_current(struct viewer *v) {
	job_stop(v->job);
	v->job = NULL;
	free_copies(v);
	if (v->shown_progress)
		fw89_progress_close(v->s);
	v->shown_progress = false;
	v->err = v->zoom_err = 0;
	v->turns = 0;
	v->level = 0;
	v->scale = 0;
	v->have_info = false;
	memset(&v->info, 0, sizeof(v->info));
	if (v->n && snprintf(v->path, sizeof(v->path), "%s/%s", v->dir, v->names[v->at]) >=
	                    (int)sizeof(v->path))
		v->err = -ENAMETOOLONG;
	if (!v->err && fw89_picture_probe(v->path, &v->info) == 0) {
		v->have_info = true;
		if (v->info.flags & FW89_PICTURE_UNSUPPORTED)
			v->err = -ENOTSUP;
	}
	if (!v->err) {
		/* An animation has one copy, for every zoom: its frames are decoded at that size. */
		v->job = job_start(v->path, animated(v) ? zoom_box(v) : fit_box(v));
		watch(v);
		v->job_zoom = false;
		v->started = fw89_ms();
		v->due = 0;
		if (!v->job)
			v->err = -ENOMEM;
	}
	fw89_app_set_label(v->app, fw89_path_name(v->path));
	fw89_screen_rebuild(v->s);
}

static int by_name(const void *a, const void *b) {
	return fw89_collate(*(char *const *)a, *(char *const *)b);
}

static void free_names(struct viewer *v) {
	for (unsigned i = 0; i < v->n; i++)
		free(v->names[i]);
	free(v->names);
	v->names = NULL;
	v->n = v->at = 0;
}

/* The pictures in path's folder, path among them even if its name isn't a picture's. */
static void load_folder(struct viewer *v, const char *path) {
	free_names(v);
	size_t pl = fw89_path_parent_len(path);
	snprintf(v->dir, sizeof(v->dir), "%.*s", (int)pl, path);
	const char *self = fw89_path_name(path);
	unsigned cap = 0;
	DIR *d = opendir(v->dir);
	struct dirent *e;
	while (d && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || (!fw89_picture_name(e->d_name) && strcmp(e->d_name, self)))
			continue;
		if (v->n == cap) {
			char **m = realloc(v->names, (cap = cap ? cap * 2 : 32) * sizeof(*m));
			if (!m)
				break;
			v->names = m;
		}
		if ((v->names[v->n] = strdup(e->d_name)) != NULL)
			v->n++;
	}
	if (d)
		closedir(d);
	qsort(v->names, v->n, sizeof(*v->names), by_name);
	for (unsigned i = 0; i < v->n; i++)
		if (!strcmp(v->names[i], self))
			v->at = i;
	if (!v->n) {
		/* The folder can't be listed: the picture alone. */
		v->names = malloc(sizeof(*v->names));
		if (v->names && (v->names[0] = strdup(self)) != NULL)
			v->n = 1;
	}
}

static void step(struct viewer *v, int by) {
	if (v->n < 2)
		return;
	v->at = (v->at + v->n + (unsigned)(by > 0 ? 1 : v->n - 1)) % v->n;
	open_current(v);
}

static void rotate(struct viewer *v) {
	v->turns = (v->turns + 1) & 3;
	if (!v->fit.px)
		return;
	v->scale = 0; /* centred again */
	set_level(v, v->level);
}

/* --- Info ------------------------------------------------------------------------------------- */

#define INFO_ROWS 6

struct info {
	unsigned n;
	const char *label[INFO_ROWS];
	char value[INFO_ROWS][128];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct info *in = fw89_screen_ctx(s);
	r->label = fw89_tr(in->label[i]);
	r->sub = in->value[i];
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
}

static void info_build(fw89_screen *s) {
	struct info *in = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("pictures.info_title"));
	fw89_list(s, in->n, FW89_ROW_DOUBLE, info_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_destroy(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v && v->info_s == s)
		v->info_s = NULL;
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def info_def = {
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
	info_add(in, "pictures.name_label", fw89_path_name(v->path));
	struct fw89_picture_info pi = v->info;
	if (v->have_info || fw89_picture_probe(v->path, &pi) == 0) {
		static const struct {
			uint8_t flag;
			const char *key;
		} kinds[] = {{FW89_PICTURE_PROGRESSIVE, "pictures.kind_progressive"},
		        {FW89_PICTURE_INTERLACED, "pictures.kind_interlaced"},
		        {FW89_PICTURE_ANIMATED, "pictures.kind_animated"}};
		size_t o = (size_t)snprintf(a, sizeof(a), "%s", fw89_picture_format_name(pi.format));
		for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
			if (pi.flags & kinds[i].flag && o < sizeof(a))
				o += (size_t)snprintf(a + o, sizeof(a) - o, ", %s", fw89_tr(kinds[i].key));
		if (pi.format == FW89_PICTURE_WEBP && o < sizeof(a))
			snprintf(a + o, sizeof(a) - o, ", %s",
			        fw89_tr(pi.flags & FW89_PICTURE_LOSSLESS ? "pictures.kind_lossless"
			                                                 : "pictures.kind_lossy"));
		info_add(in, "pictures.format", a);
		char w[12], h[12], wh[48];
		snprintf(w, sizeof(w), "%u", (unsigned)pi.w);
		snprintf(h, sizeof(h), "%u", (unsigned)pi.h);
		subst(wh, sizeof(wh), "pictures.pixels_value", "w", w);
		const char *at = strstr(wh, "{h}");
		if (at)
			snprintf(b, sizeof(b), "%.*s%s%s", (int)(at - wh), wh, h, at + 3);
		else
			snprintf(b, sizeof(b), "%s", wh);
		info_add(in, "pictures.pixels", b);
		if (pi.frames > 1) {
			snprintf(a, sizeof(a), "%u", pi.frames);
			info_add(in, "pictures.frames", a);
		}
		if (pi.flags & FW89_PICTURE_PREVIEW)
			info_add(in, "pictures.shown", fw89_tr("pictures.shown_preview"));
	}
	struct stat st;
	if (stat(v->path, &st) == 0) {
		fw89_format_size(a, sizeof(a), (uint64_t)st.st_size);
		info_add(in, "pictures.file_size", a);
		if (st.st_mtime > 0) {
			int32_t tz = 0;
			struct tm tm;
			fw89_sys_get(FW89_SYS_TIMEZONE_MIN, &tz);
			time_t t = st.st_mtime + (time_t)tz * 60;
			gmtime_r(&t, &tm);
			snprintf(a, sizeof(a), "%02d.%02d.%04d %02d:%02d", tm.tm_mday, tm.tm_mon + 1,
			        tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
			info_add(in, "pictures.modified", a);
		}
	}
	if (!(v->info_s = fw89_screen_push(v->app, &info_def, in)))
		free(in);
}

/* --- The screen ------------------------------------------------------------------------------- */

static void layout(struct viewer *v) {
	int w = fw89_ui_size(FW89_SIZE_SCREEN_W), h = fw89_ui_size(FW89_SIZE_SCREEN_H);
	if (!v->full)
		h -= fw89_ui_size(FW89_SIZE_STATUS_BAR) + fw89_ui_size(FW89_SIZE_HEADER) +
		     fw89_ui_size(FW89_SIZE_SOFTKEY_BAR);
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
	fw89_screen_style(s, v->full ? FW89_SCREEN_FULLSCREEN : FW89_SCREEN_NO_PAD);
	fw89_title_data(s, fw89_path_name(v->path));
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
	if (v->err && v->err != -ECANCELED) {
		char why[96];
		error_text(v, why, sizeof(why));
		fw89_empty(s, FW89_ICON_WARNING, fw89_tr("pictures.cant_open"), why);
		update_pill(v);
	} else if (v->err == -ECANCELED || !v->view) {
		fw89_empty(s, FW89_ICON_FILE_IMAGE, fw89_path_name(v->path), "");
		update_pill(v);
	} else {
		fw89_el root = fw89_panel(s, FW89_GAP_0);
		v->img = fw89_el_image(s, root, 0, v->view, v->vw, v->vh, v->vw);
		v->has_img = true;
		/* The view may have changed size (full screen): the levels with it. */
		if (v->fit.px)
			set_level(v, v->level);
		else
			render(v);
		update_pill(v);
	}
	v->building = false;
}

static void toggle_full(struct viewer *v) {
	v->full = !v->full;
	fw89_screen_rebuild(v->s);
}

static void zoom_by(struct viewer *v, int by) {
	if (!v->fit.px)
		return;
	float l[3];
	unsigned n = levels(v, l);
	if (by > 0 && v->level + 1 < n)
		set_level(v, v->level + 1);
	else if (by < 0 && v->level > 0)
		set_level(v, v->level - 1);
}

static void set_wallpaper(struct viewer *v) {
	int r = fw89_wallpaper_set(v->path);
	fw89_toast(fw89_tr(r ? "pictures.cant_wallpaper" : "pictures.wallpaper_set"),
	        r ? FW89_ICON_WARNING | FW89_ICON_FILL : FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
}

static const char *const option_keys[] = {"pictures.full_screen", "pictures.zoom_in",
        "pictures.zoom_out", "pictures.rotate", "pictures.info", "pictures.wallpaper"};
#define N_OPTIONS (sizeof(option_keys) / sizeof(option_keys[0]))

static void option_chosen(fw89_screen *s, int i) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	switch (i) {
		case 0:
			toggle_full(v);
			break;
		case 1:
			zoom_by(v, 1);
			break;
		case 2:
			zoom_by(v, -1);
			break;
		case 3:
			rotate(v);
			break;
		case 4:
			push_info(v);
			break;
		case 5:
			set_wallpaper(v);
			break;
		default:
			break;
	}
}

static void options(struct viewer *v) {
	const char *items[N_OPTIONS];
	for (size_t i = 0; i < N_OPTIONS; i++)
		items[i] = fw89_tr(option_keys[i]);
	fw89_sheet(v->s, NULL, items, N_OPTIONS, 0, option_chosen);
}

static void pan(struct viewer *v, int dx, int dy) {
	v->cx += dx * v->vw / 4;
	v->cy += dy * v->vh / 4;
	clamp_centre(v);
	render(v);
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	bool press = k->type == FW89_KEY_PRESS;
	switch (k->role) {
		case FW89_ROLE_SOFT_LEFT:
			if (press)
				options(v);
			return true;
		case FW89_ROLE_CENTER:
			if (press)
				toggle_full(v);
			return true;
		case FW89_ROLE_LEFT:
		case FW89_ROLE_RIGHT: {
			int by = k->role == FW89_ROLE_LEFT ? -1 : 1;
			if (zoomed(v))
				pan(v, by, 0);
			else if (press)
				step(v, by);
			return true;
		}
		case FW89_ROLE_UP:
		case FW89_ROLE_DOWN:
			if (zoomed(v))
				pan(v, 0, k->role == FW89_ROLE_UP ? -1 : 1);
			return true;
		default:
			break;
	}
	if (!press)
		return false;
	switch (k->code) {
		case FW89_KC_HASH:
			zoom_by(v, 1);
			return true;
		case FW89_KC_STAR:
			zoom_by(v, -1);
			return true;
		case FW89_KC_NUM0:
			rotate(v);
			return true;
		case FW89_KC_NUM1:
			step(v, -1);
			return true;
		case FW89_KC_NUM3:
			step(v, 1);
			return true;
		case FW89_KC_NUM5:
			push_info(v);
			return true;
		default:
			return false;
	}
}

static const char *view_where(fw89_screen *s) {
	return fw89_path_name(viewer_of(fw89_screen_app(s))->path);
}

static void view_destroy(fw89_screen *s) {
	struct viewer *v = viewer_of(fw89_screen_app(s));
	if (v->s == s)
		v->s = NULL;
}

static const struct fw89_screen_def view_def = {.id = "picture",
        .build = view_build,
        .key = view_key,
        .destroy = view_destroy,
        .where = view_where};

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
	if (!arg || arg[0] != '/' || !v->s)
		return;
	/* Back to the picture's own screen if Info is on top. */
	if (v->info_s)
		fw89_screen_pop(v->info_s);
	load_folder(v, arg);
	snprintf(v->path, sizeof(v->path), "%s", arg);
	open_current(v);
}

static void pictures_destroy(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	if (!v)
		return;
	job_stop(v->job);
	unwatch(v);
	free_copies(v);
	free_names(v);
	free(v->view);
	free(v);
}

static void pictures_pause(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	v->paused = true;
	unwatch(v);
}

static void pictures_resume(fw89_app *app) {
	struct viewer *v = viewer_of(app);
	v->paused = false;
	watch(v);
}

/* fw89 pictures open PATH: as Files opens it; fw89 pictures state: what the viewer shows, with
   the fit copy's decode time (ms) and peak heap (bytes; JPEG only). */
static int pictures_command(fw89_app *app, int argc, char *argv[]) {
	struct viewer *v = viewer_of(app);
	if (argc == 2 && !strcmp(argv[0], "open")) {
		pictures_open(app, argv[1]);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "state")) {
		printf("pictures: %s %u/%u %s %ux%u copy %ux%u zoom %u%% turns %u err %d%s ms %u peak "
		       "%u%s\n",
		        fw89_path_name(v->path), v->n ? v->at + 1 : 0, v->n,
		        fw89_picture_format_name(v->info.format), (unsigned)v->info.w, (unsigned)v->info.h,
		        (unsigned)v->fit.w, (unsigned)v->fit.h, (unsigned)(v->scale * 100 + 0.5f),
		        total_turns(v), v->err, v->info.flags & FW89_PICTURE_PREVIEW ? " preview" : "",
		        (unsigned)v->took, (unsigned)v->mem_peak, v->job ? " busy" : "");
		return 0;
	}
	return -1;
}

const struct fw89_app_def fw89_app_pictures = {.id = "pictures",
        .name = "pictures.name",
        .status = "pictures.status",
        .icon = FW89_ICON_FILE_IMAGE,
        .create = pictures_create,
        .resume = pictures_resume,
        .pause = pictures_pause,
        .destroy = pictures_destroy,
        .open = pictures_open,
        .menu_hidden = true,
        .command = pictures_command};
