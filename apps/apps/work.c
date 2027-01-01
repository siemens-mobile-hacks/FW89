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
	int poll;
	atomic_bool dropped, ended;
	atomic_int users; /* the thread and the UI: the last one frees it */
};

static atomic_uint running; /* threads */
static unsigned undone;     /* pieces of work whose done() is still to come; the UI's */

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
	fw89_app_post(w->poll);
	unuse(w);
	atomic_fetch_sub(&running, 1);
	return NULL;
}

static void poll_end(void *ctx) {
	struct work *w = ctx;
	if (!atomic_load(&w->ended))
		return;
	fw89_timer_stop(w->poll);
	undone--;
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
	w->poll = fw89_app_listen(app, poll_end, w);
	pthread_t thread;
	pthread_attr_t attr;
	work_attr(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	atomic_fetch_add(&running, 1);
	int err = w->poll > 0 ? pthread_create(&thread, &attr, run, w) : -1;
	pthread_attr_destroy(&attr);
	if (err) {
		atomic_fetch_sub(&running, 1);
		fw89_timer_stop(w->poll);
		free(w);
		return NULL;
	}
	undone++;
	return w;
}

void work_drop(struct work *w) {
	if (!w)
		return;
	fw89_timer_stop(w->poll);
	undone--;
	atomic_store(&w->dropped, true);
	unuse(w);
}

bool work_rest(unsigned ms) {
	for (unsigned t = 0; atomic_load(&running) && t < ms; t += 10)
		usleep(10 * 1000);
	return !undone;
}
