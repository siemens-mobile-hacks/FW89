/* SPDX-License-Identifier: MIT */
#include <sched.h>
#include <stdlib.h>
#include <unistd.h>

#include "work.h"

#define POLL_MS    50
#define STACK_SIZE (16 * 1024)

struct work {
	const struct work_def *def;
	void *arg;
	fw89_timer *poll;
	atomic_bool dropped, ended;
	atomic_int users; /* the thread and the UI: the last one frees it */
};

static void unuse(struct work *w) {
	if (atomic_fetch_sub(&w->users, 1) != 1)
		return;
	w->def->release(w->arg);
	free(w);
}

static void *run(void *arg) {
	struct work *w = arg;
	w->def->run(w->arg, &w->dropped);
	atomic_store(&w->ended, true);
	unuse(w);
	return NULL;
}

static void poll_end(void *ctx) {
	struct work *w = ctx;
	if (!atomic_load(&w->ended))
		return;
	fw89_timer_stop(w->poll);
	w->def->done(w->arg);
	unuse(w);
}

void work_attr(pthread_attr_t *attr, size_t stack) {
	struct sched_param me;
	int policy;
	pthread_attr_init(attr);
	pthread_attr_setstacksize(attr, stack);
	if (pthread_getschedparam(pthread_self(), &policy, &me) == 0 && policy != SCHED_OTHER) {
		struct sched_param low = {.sched_priority = me.sched_priority > 11 ? me.sched_priority - 10
		                                                                    : 1};
		pthread_attr_setschedpolicy(attr, policy);
		pthread_attr_setschedparam(attr, &low);
		pthread_attr_setinheritsched(attr, PTHREAD_EXPLICIT_SCHED);
	}
}

struct work *work_start(fw89_app *app, const struct work_def *def, void *arg) {
	struct work *w = calloc(1, sizeof(*w));
	if (!w)
		return NULL;
	w->def = def;
	w->arg = arg;
	atomic_store(&w->users, 2);
	w->poll = fw89_timer_start(app, POLL_MS, true, poll_end, w);
	pthread_t thread;
	pthread_attr_t attr;
	work_attr(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int err = w->poll ? pthread_create(&thread, &attr, run, w) : -1;
	pthread_attr_destroy(&attr);
	if (err) {
		fw89_timer_stop(w->poll);
		free(w);
		return NULL;
	}
	return w;
}

void work_drop(struct work *w) {
	if (!w)
		return;
	fw89_timer_stop(w->poll);
	atomic_store(&w->dropped, true);
	unuse(w);
}

bool work_wait(struct work *w, unsigned ms) {
	for (unsigned t = 0; w && !atomic_load(&w->ended); t += 10) {
		if (t >= ms)
			return false;
		usleep(10 * 1000);
	}
	if (w)
		poll_end(w);
	return true;
}
