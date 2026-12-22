/* SPDX-License-Identifier: MIT */
/*
 * The threads of apps from modules (module.h): the stand-ins that apps link to for pthread_create
 * and pthread_exit count them, because an app may close while a thread it let go of still runs its
 * code (a page load that waits for a name lookup). That code stays until the thread ends.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

#include "module.h"

#ifdef __NuttX__
#include <platform/program.h>
#endif

struct thread {
	struct thread *next;
	void *(*fn)(void *arg);
	void *arg;
	pthread_t self;
	bool started; /* self is set */
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct thread *g_threads;

static void forget(struct thread *t) {
	pthread_mutex_lock(&g_lock);
	for (struct thread **p = &g_threads; *p; p = &(*p)->next)
		if (*p == t) {
			*p = t->next;
			break;
		}
	pthread_mutex_unlock(&g_lock);
	free(t);
}

static void *run(void *arg) {
	struct thread *t = arg;
	pthread_mutex_lock(&g_lock);
	t->self = pthread_self();
	t->started = true;
	pthread_mutex_unlock(&g_lock);
	void *ret = t->fn(t->arg);
	forget(t);
	return ret;
}

int module_thread_create(
        pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
#ifdef __NuttX__
	/* A console program's threads end with its task, without returning. */
	if (program_self())
		return pthread_create(thread, attr, fn, arg);
#endif
	struct thread *t = calloc(1, sizeof(*t));
	if (!t)
		return EAGAIN;
	t->fn = fn;
	t->arg = arg;
	pthread_mutex_lock(&g_lock);
	t->next = g_threads;
	g_threads = t;
	pthread_mutex_unlock(&g_lock);
	int ret = pthread_create(thread, attr, run, t);
	if (ret)
		forget(t);
	return ret;
}

void module_thread_exit(void *value) {
	pthread_t self = pthread_self();
	pthread_mutex_lock(&g_lock);
	struct thread *t = g_threads;
	while (t && !(t->started && pthread_equal(t->self, self)))
		t = t->next;
	pthread_mutex_unlock(&g_lock);
	if (t)
		forget(t);
	pthread_exit(value);
}

uintptr_t module_thread_in(uintptr_t start, uintptr_t end) {
	uintptr_t found = 0;
	pthread_mutex_lock(&g_lock);
	for (struct thread *t = g_threads; t && !found; t = t->next)
		if ((uintptr_t)t->fn >= start && (uintptr_t)t->fn < end)
			found = (uintptr_t)t->fn;
	pthread_mutex_unlock(&g_lock);
	return found;
}
