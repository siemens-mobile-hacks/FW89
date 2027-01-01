/* SPDX-License-Identifier: MIT */
#pragma once

#include <pthread.h>
#include <sched.h>

/* A lock that the UI takes too. The threads behind the list of Java programs are below a running
   MIDlet, and the kernel has no priority inheritance: preempted while it held a plain mutex, such a
   thread kept the UI waiting for as long as the MIDlet computed, until the watchdog switched the
   phone off. So who holds this one runs just below the UI. Unlock in the reverse order. */
#define JARS_LOCK_PRIORITY 99

struct jars_lock {
	pthread_mutex_t mutex;
	int own; /* under mutex: its holder's priority before */
};
#define JARS_LOCK_INITIALIZER {.mutex = PTHREAD_MUTEX_INITIALIZER}

static inline void jars_lock(struct jars_lock *l) {
	int own = JARS_LOCK_PRIORITY;
#ifdef __NuttX__
	struct sched_param p;
	int policy;
	if (!pthread_getschedparam(pthread_self(), &policy, &p) &&
	        p.sched_priority < JARS_LOCK_PRIORITY &&
	        !pthread_setschedprio(pthread_self(), JARS_LOCK_PRIORITY))
		own = p.sched_priority;
#endif
	pthread_mutex_lock(&l->mutex);
	l->own = own;
}

static inline void jars_unlock(struct jars_lock *l) {
	const int own = l->own;
	pthread_mutex_unlock(&l->mutex);
#ifdef __NuttX__
	if (own < JARS_LOCK_PRIORITY)
		pthread_setschedprio(pthread_self(), own);
#else
	(void)own;
#endif
}
