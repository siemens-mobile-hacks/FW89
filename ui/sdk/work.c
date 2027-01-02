/* SPDX-License-Identifier: MIT */
/* UI thread owns slots and callbacks. Only cancellation and publication of results cross
 * threads. A slot remains occupied through release, pinning its app's module. */
#include "work.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stddef.h>
#include <sched.h>
#include <fw89/system/fs.h>
#include <safefile/unfinished.h>
#include <ui/port.h>

enum {
	CAPACITY = 8,
	WORKERS = 2
};
enum phase {
	FREE,
	QUEUED,
	RUNNING,
	FINISHED,
	RELEASING
};

struct job {
	int id;
	enum phase phase;
	bool canceled;
	fw89_app *app;
	struct fw89_work_definition def;
	void *context;
	int status;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct job jobs[CAPACITY];
static int last_id;

int fw89_work_start(fw89_app *app, const struct fw89_work_definition *def, void *context) {
	if (!app || !def || !def->run || !ui_work_accepts(app))
		return -EINVAL;
	if (last_id == INT_MAX)
		return -EOVERFLOW;
	int id = -EAGAIN;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < CAPACITY; i++)
		if (jobs[i].phase == FREE) {
			id = ++last_id;
			jobs[i] = (struct job){
			        .id = id, .phase = QUEUED, .app = app, .def = *def, .context = context};
			break;
		}
	pthread_mutex_unlock(&lock);
	if (id > 0)
		ui_port_wake();
	return id;
}

bool fw89_work_is_canceled(int id) {
	bool canceled = true;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < CAPACITY; i++)
		if (jobs[i].id == id && jobs[i].phase != FREE)
			canceled = jobs[i].canceled || jobs[i].phase >= FINISHED;
	pthread_mutex_unlock(&lock);
	return canceled;
}

static void cancel(int id, fw89_app *app) {
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < CAPACITY; i++) {
		struct job *j = &jobs[i];
		if (j->phase != FREE && (app ? j->app == app : j->id == id)) {
			j->canceled = true;
			if (j->phase == QUEUED)
				j->phase = FINISHED;
		}
	}
	pthread_mutex_unlock(&lock);
	ui_port_wake();
}

void fw89_work_cancel(int id) {
	if (id > 0)
		cancel(id, NULL);
}

void ui_work_cancel_app(fw89_app *app) {
	cancel(0, app);
}

bool fw89_unfinished_begin(void) {
	return unfinished_begin();
}

void fw89_unfinished_end(void) {
	unfinished_end();
}

bool ui_work_pending(const fw89_app *app) {
	/* App pointers are installed and removed only by the UI thread. */
	for (unsigned i = 0; i < CAPACITY; i++)
		if (jobs[i].app && (!app || jobs[i].app == app))
			return true;
	return false;
}

static void *worker(void *arg) {
	struct job *j = arg;
	int status = -ECANCELED;
	if (!fw89_work_is_canceled(j->id) && unfinished_begin()) {
		status = j->def.run(j->id, j->context);
		unfinished_end();
	}
	pthread_mutex_lock(&lock);
	j->status = status;
	j->phase = FINISHED;
	pthread_mutex_unlock(&lock);
	ui_port_wake();
	return NULL;
}

static int dispatch(struct job *j) {
	pthread_attr_t attr;
	int err = pthread_attr_init(&attr);
	if (err)
		return -err;
	unsigned bytes = j->def.stack_bytes ? j->def.stack_bytes : FW89_WORK_DEFAULT_STACK_BYTES;
#ifndef __NuttX__
	/* Host sanitizers use more stack than the target. */
	if (bytes < 256 * 1024)
		bytes = 256 * 1024;
#endif
	err = pthread_attr_setstacksize(&attr, bytes);
#ifdef __NuttX__
	struct sched_param sp;
	int policy;
	if (!err)
		err = pthread_getschedparam(pthread_self(), &policy, &sp);
	if (!err && sp.sched_priority > sched_get_priority_min(policy)) {
		sp.sched_priority--;
		err = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		if (!err)
			err = pthread_attr_setschedpolicy(&attr, policy);
		if (!err)
			err = pthread_attr_setschedparam(&attr, &sp);
	}
#endif
	if (!err)
		err = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_t thread;
	if (!err)
		err = pthread_create(&thread, &attr, worker, j);
	pthread_attr_destroy(&attr);
	return -err;
}

bool ui_work_tick(void) {
	/* Jobs submitted during done/release wait until the next turn. */
	int through = last_id;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; i < CAPACITY; i++) {
		struct job *j = &jobs[i];
		if (j->phase != FINISHED || j->id > through)
			continue;
		bool deliver = !j->canceled && j->def.done;
		j->phase = RELEASING;
		pthread_mutex_unlock(&lock);
		if (deliver)
			j->def.done(j->status, j->context);
		if (j->def.release)
			j->def.release(j->context);
		pthread_mutex_lock(&lock);
		*j = (struct job){0};
	}
	unsigned active = 0;
	for (unsigned i = 0; i < CAPACITY; i++)
		active += jobs[i].phase == RUNNING;
	while (active < WORKERS) {
		struct job *next = NULL;
		for (unsigned i = 0; i < CAPACITY; i++)
			if (jobs[i].phase == QUEUED && jobs[i].id <= through &&
			        (!next || jobs[i].id < next->id))
				next = &jobs[i];
		if (!next)
			break;
		next->phase = RUNNING;
		int err = dispatch(next);
		if (err) {
			next->status = err;
			next->phase = FINISHED;
			ui_port_wake();
		} else {
			active++;
		}
	}
	pthread_mutex_unlock(&lock);
	return ui_work_pending(NULL);
}
