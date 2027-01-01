/* SPDX-License-Identifier: MIT */
/* The icons of the rows shown, and the thread that decodes those that aren't kept (icon.h). */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/system/jars.h>

#include "icon.h"
#include "work.h"

#define ICONS_MAX  96
#define POLL_MS    100
#define STACK_SIZE (16 * 1024)

enum {
	I_NONE,
	I_WANTED,
	I_BUSY,
	I_DONE,
	I_FAILED
};

struct icon {
	char path[FW89_JAVA_PATH_MAX + 1];
	uint32_t stamp;
	uint32_t used; /* c->clock when a row last showed it */
	uint8_t state;
	uint16_t *px;
	uint16_t w, h;
};

struct icons {
	fw89_app *app;
	fw89_screen *screen;
	unsigned box;
	uint32_t bg;
	pthread_mutex_t lock;
	struct icon *items[ICONS_MAX];
	unsigned n;
	uint32_t clock;
	/* Under lock. */
	pthread_t thread;
	bool running, joinable, quit, fresh;
	int poll;
};

struct icons *icons_new(fw89_app *app, unsigned box, uint32_t bg) {
	struct icons *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->app = app;
	c->box = box;
	c->bg = bg;
	pthread_mutex_init(&c->lock, NULL);
	return c;
}

static void destroy(struct icons *c) {
	for (unsigned i = 0; i < c->n; i++) {
		free(c->items[i]->px);
		free(c->items[i]);
	}
	pthread_mutex_destroy(&c->lock);
	free(c);
}

/* Only for a thread that has cleared running. */
static void join(struct icons *c) {
	if (c->joinable) {
		pthread_join(c->thread, NULL);
		c->joinable = false;
	}
}

void icons_free(struct icons *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	fw89_timer_stop(c->poll);
	c->quit = true;
	bool running = c->running;
	if (running) /* it can be long in a read: it frees c when it ends */
		pthread_detach(c->thread);
	pthread_mutex_unlock(&c->lock);
	if (running)
		return;
	join(c);
	destroy(c);
}

void icons_set_screen(struct icons *c, fw89_screen *s) {
	if (c)
		c->screen = s;
}

/* The picture over bg: *px of w x h pixels, then their alpha, becomes that of the pixels alone. */
static void flatten(uint16_t **px, unsigned w, unsigned h, uint32_t bg) {
	const size_t n = (size_t)w * h;
	const uint8_t *alpha = (const uint8_t *)(*px + n);
	const unsigned r = bg >> 19 & 31, g = bg >> 10 & 63, b = bg >> 3 & 31;
	for (size_t i = 0; i < n; i++) {
		const unsigned a = alpha[i], z = 255 - a, c = (*px)[i];
		if (a == 255)
			continue;
		(*px)[i] = (uint16_t)(((c >> 11) * a + r * z + 127) / 255 << 11 |
		                      ((c >> 5 & 63) * a + g * z + 127) / 255 << 5 |
		                      ((c & 31) * a + b * z + 127) / 255);
	}
	uint16_t *less = realloc(*px, n * sizeof(**px));
	if (less)
		*px = less;
}

/* Decodes the wanted icons, the newest first (the rows on screen now), until none is left. */
static void *run(void *arg) {
	struct icons *c = arg;
	unsigned decoded = 0;
	pthread_mutex_lock(&c->lock);
	for (;;) {
		struct icon *ic = NULL;
		for (unsigned i = c->n; i-- > 0 && !c->quit;)
			if (c->items[i]->state == I_WANTED) {
				ic = c->items[i];
				break;
			}
		if (!ic) {
			c->running = false;
			fw89_app_post(c->poll);
			break;
		}
		ic->state = I_BUSY;
		pthread_mutex_unlock(&c->lock);
		uint16_t *px = NULL, w = 0, h = 0;
		int err = jar_icons_read(ic->path, c->box, &px, &w, &h);
		if (px)
			flatten(&px, w, h, c->bg);
		decoded++;
		pthread_mutex_lock(&c->lock);
		ic->px = px;
		ic->w = w;
		ic->h = h;
		ic->state = err || !px ? I_FAILED : I_DONE;
		c->fresh |= ic->state == I_DONE;
		fw89_app_post(c->poll);
	}
	bool left = c->quit;
	pthread_mutex_unlock(&c->lock);
#if FW89_DIAGNOSTICS
	printf("apps: %u icons read from their jars\n", decoded);
#else
	(void)decoded;
#endif
	if (left)
		destroy(c);
	return NULL;
}

static void icons_poll(void *ctx) {
	struct icons *c = ctx;
	pthread_mutex_lock(&c->lock);
	bool fresh = c->fresh, running = c->running;
	c->fresh = false;
	pthread_mutex_unlock(&c->lock);
	if (!running) {
		fw89_timer_stop(c->poll);
		c->poll = 0;
		join(c);
	}
	/* Refreshing rows can start a new worker. */
	if (fresh && c->screen)
		fw89_list_refresh_visible_rows(c->screen);
}

bool icons_wait(struct icons *c, unsigned ms) {
	for (unsigned t = 0;; t += 10) {
		pthread_mutex_lock(&c->lock);
		bool running = c->running;
		pthread_mutex_unlock(&c->lock);
		if (!running)
			break;
		if (t >= ms)
			return false;
		usleep(10 * 1000);
	}
	if (c->poll > 0)
		icons_poll(c);
	return true;
}

bool icons_busy(const struct icons *c) {
	return c && c->poll;
}

static void start(struct icons *c) {
	pthread_attr_t attr;
	if (c->running)
		return;
	join(c);
	work_attr(&attr, STACK_SIZE);
	c->running = pthread_create(&c->thread, &attr, run, c) == 0;
	c->joinable = c->running;
	pthread_attr_destroy(&attr);
	if (c->running && c->poll <= 0)
		c->poll = fw89_app_listen(c->app, icons_poll, c);
}

/* A place for another icon: with the cache full, that of the one shown longest ago. */
static struct icon *place(struct icons *c) {
	struct icon *old = NULL;
	if (c->n < ICONS_MAX) {
		struct icon *ic = calloc(1, sizeof(*ic));
		if (ic)
			c->items[c->n++] = ic;
		return ic;
	}
	for (unsigned i = 0; i < c->n; i++)
		if (c->items[i]->state != I_BUSY && (!old || c->items[i]->used < old->used))
			old = c->items[i];
	if (old) {
		free(old->px);
		memset(old, 0, sizeof(*old));
	}
	return old;
}

void icons_row(struct icons *c, const char *path, uint32_t stamp, struct fw89_row *row) {
	struct icon *ic = NULL;
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	for (unsigned i = 0; i < c->n && !ic; i++)
		if (c->items[i]->stamp == stamp && !strcmp(c->items[i]->path, path))
			ic = c->items[i];
	if (!ic && (ic = place(c)) != NULL) {
		snprintf(ic->path, sizeof(ic->path), "%s", path);
		ic->stamp = stamp;
	}
	if (ic && ic->state == I_NONE && !jar_icons_get(path, stamp, c->box, &ic->px, &ic->w, &ic->h)) {
		ic->state = ic->px ? I_DONE : I_FAILED;
		if (ic->px)
			flatten(&ic->px, ic->w, ic->h, c->bg);
	}
	if (ic)
		ic->used = ++c->clock;
	if (ic && ic->state == I_DONE) {
		row->image = ic->px;
		row->image_width = ic->w;
		row->image_height = ic->h;
	} else if (ic && ic->state == I_NONE) {
		ic->state = I_WANTED;
		start(c);
	}
	pthread_mutex_unlock(&c->lock);
}

void icons_again(struct icons *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->lock);
	for (unsigned i = 0; i < c->n; i++)
		if (c->items[i]->state == I_FAILED)
			c->items[i]->state = I_NONE;
	pthread_mutex_unlock(&c->lock);
}
