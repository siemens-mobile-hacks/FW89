/* SPDX-License-Identifier: MIT */
#pragma once
#include <pthread.h>

typedef pthread_mutex_t mutex_t;
#define NXMUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
#define nxmutex_lock   pthread_mutex_lock
#define nxmutex_unlock pthread_mutex_unlock
