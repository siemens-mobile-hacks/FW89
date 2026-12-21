/* SPDX-License-Identifier: MIT */
/* One deadline, serviced by powerd's poll loop. Shutdown can also come from another thread. */
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <platform/vibra.h>

#include "vibration.h"

#define STOP_RETRY_MS 50u

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool ready, active, timed, closing;
static unsigned owner;
static uint32_t deadline;

static uint32_t clock_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

void vibration_init(void) {
	ready = power_vibra_init();
}

static int stop(void) {
	if (active && power_vibra_drive(0) < 0) {
		timed = true;
		deadline = clock_ms() + STOP_RETRY_MS;
		return -EIO;
	}
	active = timed = false;
	return 0;
}

int vibration_request(unsigned sender, int strength, int ms, bool available) {
	if (strength < 0 || strength > 100 || ms < -1)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int ret = 0;
	if (!strength || !ms) {
		if (sender == owner)
			ret = stop();
	} else if (closing || !available) {
		ret = -EBUSY;
	} else if (!ready && !(ready = power_vibra_init())) {
		ret = -EIO;
	} else {
		int code = power_vibra_drive(strength);
		if (code < 0) {
			/* Even a failed start may have reached the device. */
			if (code == -EIO)
				active = true;
			ret = stop() < 0 ? -EIO : code;
		} else {
			owner = sender;
			active = code != 0;
			timed = active && ms > 0;
			if (timed)
				deadline = clock_ms() + (uint32_t)ms;
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

uint32_t vibration_wait(void) {
	pthread_mutex_lock(&lock);
	uint32_t wait = UINT32_MAX;
	if (timed) {
		int32_t left = (int32_t)(deadline - clock_ms());
		if (left > 0)
			wait = (uint32_t)left;
		else if (stop() < 0)
			wait = STOP_RETRY_MS;
	}
	pthread_mutex_unlock(&lock);
	return wait;
}

void vibration_shutdown(void) {
	pthread_mutex_lock(&lock);
	closing = true;
	if (stop() < 0)
		stop();
	pthread_mutex_unlock(&lock);
}
