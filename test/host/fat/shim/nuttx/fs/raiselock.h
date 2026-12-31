/* SPDX-License-Identifier: MIT */
/* The volumes' lock, here a plain mutex: test_raiselock.c tests its priorities. */
#pragma once
#include <nuttx/mutex.h>

struct raiselock_s {
	mutex_t mutex;
};

static inline void raiselock_init(struct raiselock_s *l) {
	nxmutex_init(&l->mutex);
}

static inline void raiselock_destroy(struct raiselock_s *l) {
	nxmutex_destroy(&l->mutex);
}

static inline int raiselock_lock(struct raiselock_s *l) {
	return nxmutex_lock(&l->mutex);
}

static inline bool raiselock_unlock(struct raiselock_s *l) {
	nxmutex_unlock(&l->mutex);
	return false;
}
