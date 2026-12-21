/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <time.h>
#include <platform/vibra.h>

#include "vibration.h"

static uint32_t now;
static int output, failure;

int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	assert(id == CLOCK_MONOTONIC);
	ts->tv_sec = now / 1000;
	ts->tv_nsec = (now % 1000) * 1000000;
	return 0;
}

bool power_vibra_init(void) {
	output = 0;
	return true;
}

int power_vibra_drive(unsigned strength) {
	if (failure) {
		int error = failure;
		failure = 0;
		return error;
	}
	output = strength;
	return output ? 42 : 0;
}

static void curves(void) {
	struct vibra_cal cal;
	uint8_t data[10 + 5 * 7] = {1, 5};
	for (unsigned i = 0; i < 5; i++) {
		uint8_t *p = &data[10 + 7 * i];
		p[0] = 2;
		p[1] = 0x0d;
		p[2] = 0x48;
		p[4] = 200;
		p[5] = 60 + 10 * i;
		p[6] = 40 + 10 * i;
	}
	for (unsigned i = 0; i < sizeof(data); i++)
		assert(!vibra_parse(&cal, data, i));
	assert(vibra_parse(&cal, data, sizeof(data)));
	assert(vibra_code(&cal, 19, 0, 0) == 0);
	assert(vibra_code(&cal, 20, 3400, 2630) == 50);
	assert(vibra_code(&cal, 29, 3500, 3280) == 42);
	assert(vibra_code(&cal, 30, 3500, 3000) == 50);
	assert(vibra_code(&cal, 89, 3600, 3000) == 58);
	assert(vibra_code(&cal, 90, 3200, 3000) == 84);
	assert(vibra_code(&cal, 100, 4300, 3000) == 67);
	assert(vibra_code(&cal, 101, 3500, 3000) < 0);
	assert(vibra_code(&cal, 100, 4301, 3000) < 0);
	assert(vibra_code(&cal, 100, 3500, 2629) < 0);
	assert(vibra_code(&cal, 100, 3500, 3281) < 0);
	data[44] = 101;
	assert(!vibra_parse(&cal, data, sizeof(data)) && !cal.n);
	data[44] = 80;
	data[16] = 61;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[16] = 40;
	data[14] = 0;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[13] = 255;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[10] = 1;
	assert(!vibra_parse(&cal, data, sizeof(data)));
}

int main(void) {
	curves();
	now = UINT32_MAX - 20;
	vibration_init();
	assert(!output && vibration_wait() == UINT32_MAX);
	assert(vibration_request(1, 100, 40, false) == -EBUSY);
	assert(!vibration_request(1, 100, 40, true));
	now += 10;
	assert(!vibration_request(2, 60, 70, true));
	now += 30;
	assert(!vibration_request(1, 0, 0, false));
	assert(output == 60 && vibration_wait() == 40);
	now += 40;
	failure = -EIO;
	assert(vibration_wait() == 50 && output == 60);
	now += 50;
	assert(vibration_wait() == UINT32_MAX && !output);
	assert(!vibration_request(1, 80, -1, true));
	assert(output == 80 && vibration_wait() == UINT32_MAX);
	failure = -ERANGE;
	assert(vibration_request(1, 70, 50, true) == -ERANGE && !output);
	failure = -EIO;
	assert(vibration_request(1, 60, 50, true) == -EIO && !output);
	assert(!vibration_request(1, 80, 100, true));
	assert(!vibration_request(1, 0, 0, false) && !output);
	assert(!vibration_request(2, 100, 100, true));
	vibration_shutdown();
	assert(!output && vibration_request(2, 100, 100, true) == -EBUSY);
	return 0;
}
