/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <sched.h>

#include "thread.h"

int audiod_thread_start(
        pthread_t *t, const char *name, int prio, size_t stack, void *(*fn)(void *), void *arg) {
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = prio};
	int ret;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, stack ? stack : AUDIOD_STACK_OTHER);
	if (prio > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
		pthread_attr_setschedparam(&attr, &sp);
	}
	ret = pthread_create(t, &attr, fn, arg);
	if (ret != 0 && prio > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		ret = pthread_create(t, &attr, fn, arg);
	}
	pthread_attr_destroy(&attr);
	if (!ret)
		pthread_setname_np(*t, name);
	return ret;
}
