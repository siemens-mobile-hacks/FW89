/* SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <platform/watchdog.h>
#include <powerd/off_limit.h>

#include "io.h"

#ifndef OFF_LIMIT_STEP_MS
#define OFF_LIMIT_STEP_MS 500u
#endif
#define OFF_LIMIT_STACK 6144
/* Above powerd, whose own sync may be what takes too long. */
#define OFF_LIMIT_PRIORITY (POWERD_PRIORITY + 1)

static struct {
	void (*last)(void);
	uint32_t ms;
	atomic_uint until;
	pthread_mutex_t end; /* held by who does the last step, never unlocked */
} O = {.end = PTHREAD_MUTEX_INITIALIZER};

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static void beat_all(void) {
	const char *name;
	uint32_t timeout, longest;
	for (int i = 0; i < WATCHDOG_MAX_CLIENTS; i++)
		if (watchdog_client(i, &name, &timeout, &longest))
			watchdog_beat(i);
}

static void *limit(void *arg) {
	(void)arg;
	while ((int32_t)(now_ms() - atomic_load(&O.until)) < 0) {
		beat_all();
		usleep(OFF_LIMIT_STEP_MS * 1000u);
	}
	if (pthread_mutex_trylock(&O.end))
		return NULL;
	printf("powerd: files not saved in %u ms, going on\n", (unsigned int)O.ms);
	fflush(stdout);
	beat_all();
	O.last();
	return NULL;
}

void off_limit_start(uint32_t ms, void (*last)(void)) {
	O.last = last;
	O.ms = ms;
	off_limit_extend();
	int ret = powerd_thread("off-limit", OFF_LIMIT_PRIORITY, OFF_LIMIT_STACK, limit);
	if (ret != 0)
		printf("powerd: off-limit thread failed %d\n", -ret);
}

void off_limit_extend(void) {
	atomic_store(&O.until, now_ms() + O.ms);
}

void off_limit_last(void) {
	if (pthread_mutex_trylock(&O.end))
		for (;;)
			pause();
}
