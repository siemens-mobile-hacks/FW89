/* SPDX-License-Identifier: MIT */
/* The cache of the icons and the thread that decodes them (icon.h). */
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
	fw89_timer *poll;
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

/* Decodes the wanted icons, the newest first (the rows on screen now), until none is left. */
static void *run(void *arg) {
	struct icons *c = arg;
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
			break;
		}
		ic->state = I_BUSY;
		pthread_mutex_unlock(&c->lock);
		uint16_t *px = NULL, w = 0, h = 0;
		char jad[FW89_JAVA_PATH_MAX + 1];
		jar_jad(ic->path, jad, sizeof(jad));
		int err = jar_icon(ic->path, jad, c->box, c->bg, &px, &w, &h);
		pthread_mutex_lock(&c->lock);
		ic->px = px;
		ic->w = w;
		ic->h = h;
		ic->state = err || !px ? I_FAILED : I_DONE;
		c->fresh |= ic->state == I_DONE;
	}
	bool left = c->quit;
	pthread_mutex_unlock(&c->lock);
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
	if (fresh && c->screen)
		fw89_list_refresh(c->screen);
	if (!running) {
		fw89_timer_stop(c->poll);
		c->poll = NULL;
		join(c);
	}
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
	if (c->poll)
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
	if (c->running && !c->poll)
		c->poll = fw89_timer_start(c->app, POLL_MS, true, icons_poll, c);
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
	if (ic)
		ic->used = ++c->clock;
	if (ic && ic->state == I_DONE) {
		row->image = ic->px;
		row->image_w = ic->w;
		row->image_h = ic->h;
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
