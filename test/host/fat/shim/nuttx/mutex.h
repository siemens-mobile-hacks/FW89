/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdlib.h>
typedef int mutex_t;
#define nxmutex_init(m)    (*(m) = 0)
#define nxmutex_destroy(m) ((void)(m))
static inline int nxmutex_lock(mutex_t *m) {
	if (*m)
		abort();
	*m = 1;
	return 0;
}
static inline int nxmutex_unlock(mutex_t *m) {
	*m = 0;
	return 0;
}
