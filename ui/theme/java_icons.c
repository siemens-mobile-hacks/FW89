/* SPDX-License-Identifier: MIT */
/*
 * Java programs' own icons where a target is drawn: the main menu, Speed dial, Settings, Main menu
 * (doc/ui/README.md, "Targets"): the kept ones (fw89/system/jars.h) at once, others by a thread
 * from the jars, each once per size. A program whose file is gone keeps the one it had.
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/system/jars.h>
#include <fw89/system/target.h>

#include "ui/core.h"

#define ICONS_MAX  (FW89_MENU_PLACES + 12) /* a full menu and Speed dial */
#define POLL_MS    50
#define STACK_SIZE (16 * 1024)

enum { WANTED, BUSY, READ, DONE };

struct java_icon {
	char path[FW89_JAVA_PATH_MAX + 1];
	unsigned max;
	uint32_t stamp; /* 0: not of a file that is there */
	uint32_t used;
	uint8_t state; /* under lock; READ and DONE are only the UI's */
	uint16_t *px;  /* READ: what the thread made, NULL if it couldn't */
	uint16_t w, h;
	struct ui_image *im; /* DONE, or that of the file before it */
};

static struct java_icon *icons[ICONS_MAX];
static uint32_t clock_;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool running; /* the thread; under lock */
static lv_timer_t *poll;
static const fw89_screen *asked; /* the screen that wants them */

static struct java_icon *next_wanted(void) {
	for (unsigned i = 0; i < ICONS_MAX; i++)
		if (icons[i] && icons[i]->state == WANTED)
			return icons[i];
	return NULL;
}

static void *reader(void *arg) {
	(void)arg;
	pthread_mutex_lock(&lock);
	for (struct java_icon *ic; (ic = next_wanted());) {
		uint16_t *px = NULL, w = 0, h = 0;
		ic->state = BUSY; /* it stays, and so do its path and size */
		pthread_mutex_unlock(&lock);
		jar_icons_read(ic->path, ic->max, &px, &w, &h);
		pthread_mutex_lock(&lock);
		ic->px = px;
		ic->w = w;
		ic->h = h;
		ic->state = READ;
		if (!px && access(ic->path, F_OK))
			ic->stamp = 0; /* the card went: again when it is back */
	}
	running = false;
	pthread_mutex_unlock(&lock);
	return NULL;
}

static void take(lv_timer_t *t) {
	unsigned fresh = 0;
	pthread_mutex_lock(&lock);
	bool more = running;
	for (unsigned i = 0; i < ICONS_MAX; i++) {
		struct java_icon *ic = icons[i];
		if (!ic || ic->state != READ)
			continue;
		ui_image_release(ic->im);
		ic->im = ic->px ? ui_image_new(ic->px, ic->w, ic->h) : NULL;
		free(ic->px);
		ic->px = NULL;
		ic->state = DONE;
		fresh += ic->im != NULL;
	}
	pthread_mutex_unlock(&lock);
	if (!more) {
		lv_timer_delete(t);
		poll = NULL;
	}
	if (fresh)
		printf("ui: %u Java icons read\n", fresh);
	fw89_screen *front = ui_front();
	if (fresh && front && front == asked)
		fw89_screen_rebuild(front);
}

static void start(void) {
	if (!poll)
		poll = lv_timer_create(take, POLL_MS, NULL);
	if (running || !poll)
		return;
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	struct sched_param prio;
	int policy;
	if (!pthread_getschedparam(pthread_self(), &policy, &prio) && policy != SCHED_OTHER) {
		prio.sched_priority = prio.sched_priority > 11 ? prio.sched_priority - 10 : 1;
		pthread_attr_setschedpolicy(&attr, policy);
		pthread_attr_setschedparam(&attr, &prio);
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	}
	running = !pthread_create(&thread, &attr, reader, NULL);
	pthread_attr_destroy(&attr);
}

/* The kept icon of the file there now, or of the last one that was there (stamp 0). */
static bool kept(struct java_icon *ic, uint32_t stamp) {
	uint16_t *px, w, h;
	if (jar_icons_get(ic->path, stamp, ic->max, &px, &w, &h))
		return false;
	ui_image_release(ic->im);
	ic->im = px ? ui_image_new(px, w, h) : NULL;
	free(px);
	return true;
}

/* The entry of path in this size, or the place for it: that of the icon shown longest ago. *fresh:
   it is new. */
static struct java_icon *entry(const char *path, unsigned max, bool *fresh) {
	struct java_icon **place = NULL;
	for (unsigned i = 0; i < ICONS_MAX; i++) {
		struct java_icon *ic = icons[i];
		if (ic && ic->max == max && !strcmp(ic->path, path))
			return ic;
		if (!ic) {
			if (!place || *place)
				place = &icons[i];
		} else if (ic->state == DONE && (!place || (*place && ic->used < (*place)->used))) {
			place = &icons[i];
		}
	}
	if (!place)
		return NULL;
	if (*place)
		ui_image_release((*place)->im);
	else
		*place = malloc(sizeof(**place));
	struct java_icon *ic = *place;
	if (ic) {
		memset(ic, 0, sizeof(*ic));
		strcpy(ic->path, path);
		ic->max = max;
		ic->state = DONE;
		*fresh = true;
	}
	return ic;
}

struct ui_image *ui_java_icon(const char *path, unsigned max) {
	uint32_t stamp;
	bool fresh = false;
	struct ui_image *im = NULL;
	if (strlen(path) > FW89_JAVA_PATH_MAX)
		return NULL;
	bool there = jar_stamp(path, &stamp, NULL);
	pthread_mutex_lock(&lock);
	struct java_icon *ic = entry(path, max, &fresh);
	if (ic) {
		ic->used = ++clock_;
		if (there && ic->state == DONE && ic->stamp != stamp) {
			ic->stamp = stamp;
			if (!kept(ic, stamp))
				ic->state = WANTED;
		} else if (!there && fresh) {
			kept(ic, 0);
		}
		if (ic->state != DONE)
			asked = ui_front();
		if (ic->state == WANTED)
			start();
		im = ic->im;
		if (im)
			ui_image_hold(im);
	}
	pthread_mutex_unlock(&lock);
	return im;
}
