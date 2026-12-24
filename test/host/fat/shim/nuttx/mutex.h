/* SPDX-License-Identifier: MIT */
/* A mutex that is handed over in the order of the callers, as NuttX does for equal priorities. */
#pragma once
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
	unsigned next, serving; /* tickets */
	pthread_t holder;
	int held;
} mutex_t;

/* Of all the mutexes; defined by the test. */
extern pthread_mutex_t shim_lock;
extern pthread_cond_t shim_changed;

static inline int nxmutex_init(mutex_t *m) {
	*m = (mutex_t){0};
	return 0;
}

/* The threads that wait for m. */
static inline unsigned shim_waiting(mutex_t *m) {
	pthread_mutex_lock(&shim_lock);
	unsigned n = m->next - m->serving;
	pthread_mutex_unlock(&shim_lock);
	return n ? n - 1 : 0;
}

static inline int nxmutex_destroy(mutex_t *m) {
	if (shim_waiting(m)) {
		fprintf(stderr, "a mutex is destroyed while threads wait for it\n");
		abort();
	}
	return 0;
}

static inline int nxmutex_lock(mutex_t *m) {
	pthread_mutex_lock(&shim_lock);
	if (m->held && pthread_equal(m->holder, pthread_self()))
		abort();
	unsigned ticket = m->next++;
	while (m->serving != ticket)
		pthread_cond_wait(&shim_changed, &shim_lock);
	m->holder = pthread_self();
	m->held = 1;
	pthread_mutex_unlock(&shim_lock);
	return 0;
}

static inline int nxmutex_unlock(mutex_t *m) {
	pthread_mutex_lock(&shim_lock);
	m->held = 0;
	m->serving++;
	pthread_cond_broadcast(&shim_changed);
	pthread_mutex_unlock(&shim_lock);
	return 0;
}
