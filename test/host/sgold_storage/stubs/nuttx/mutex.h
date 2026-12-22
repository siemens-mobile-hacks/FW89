/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	bool held;
} mutex_t;
#define NXMUTEX_INITIALIZER {false}

int nxmutex_lock(mutex_t *m);
int nxmutex_trylock(mutex_t *m);
int nxmutex_timedlock(mutex_t *m, unsigned timeout_ms);
int nxmutex_unlock(mutex_t *m);
