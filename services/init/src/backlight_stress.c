/* SPDX-License-Identifier: MIT */
/*
 * fw89 backlight-stress [N]: sets the backlight N times (default 200, levels 1 and 5 in turn)
 * while a thread above every service (SCHED_FIFO 200) spins 30 ms out of every 10 ms sleep, as
 * audiod's threads can when they wake the DSP after a screen-off. A PMIC write held off that long
 * must still finish: before 2026-12-11 hal/i2c's waits took the 20 ms deadline as a failure
 * without looking at the transfer again, and a screen-on could leave the backlight dark.
 * The S75's refused boost (-EPERM without a W2182, D46) counts as done. The level before the test
 * is set again at the end.
 *
 * Serial line:
 *   backlight-stress: sets=<n> failed=<n> first=<0|-errno> hog=<spins>
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <platform/display.h>

#include "debug_cmd.h"

#define HOG_PRIORITY 200
#define HOG_SPIN_MS  30
#define HOG_SLEEP_US 10000

static atomic_bool hog_stop;
static atomic_uint hog_spins;

static uint64_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void *hog(void *arg) {
	(void)arg;
	while (!atomic_load(&hog_stop)) {
		usleep(HOG_SLEEP_US);
		uint64_t until = now_ms() + HOG_SPIN_MS;
		while (now_ms() < until)
			;
		atomic_fetch_add(&hog_spins, 1);
	}
	return NULL;
}

int backlight_stress_cmd(int argc, char *argv[]) {
	int n = argc >= 2 ? atoi(argv[1]) : 200;
	unsigned int before = display_backlight_get();
	struct sched_param sp = {.sched_priority = HOG_PRIORITY};
	pthread_attr_t attr;
	pthread_t th;
	int failed = 0, first = 0;

	if (n <= 0) {
		printf("backlight-stress: usage backlight-stress [N]\n");
		return -1;
	}
	atomic_store(&hog_stop, false);
	atomic_store(&hog_spins, 0);
	pthread_attr_init(&attr);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	int err = pthread_create(&th, &attr, hog, NULL);
	pthread_attr_destroy(&attr);
	if (err != 0) {
		printf("backlight-stress: sets=0 failed=0 first=%d hog=0\n", -err);
		return -1;
	}
	for (int i = 0; i < n; i++) {
		int ret = display_backlight_set(i % 2 ? 1 : DISPLAY_BACKLIGHT_LEVELS);

		if (ret < 0 && ret != -EPERM && failed++ == 0)
			first = ret;
	}
	atomic_store(&hog_stop, true);
	pthread_join(th, NULL);
	display_backlight_set(before);
	printf("backlight-stress: sets=%d failed=%d first=%d hog=%u\n", n, failed, first,
	        atomic_load(&hog_spins));
	return failed ? -1 : 0;
}
