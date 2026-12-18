/* SPDX-License-Identifier: MIT */
/*
 * hal/adc (hal/src/adc/adc.c) on a fake register file: a conversion that is ready returns its
 * data, one that never ends times out, and a thread held off past the deadline while the
 * conversion finished still gets the data instead of -ETIMEDOUT. Nothing outside the ADC's
 * registers is touched.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/adc.h>
#include <hal/os.h>

#include "../lib/check.h"
#include "fake/fake_adc.h"

static uint64_t now_us;
/* The hal_time_us() call that comes back past the deadline, the conversion done meanwhile. */
static int held_off_at;
static int time_calls;

uint64_t hal_time_us(void) {
	if (held_off_at != 0 && ++time_calls == held_off_at) {
		now_us += 1000000;
		fake_adc_ready(true);
	}
	return now_us += 10;
}

void hal_udelay(uint32_t us) {
	now_us += us;
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

static void reset(bool ready) {
	fake_adc_ready(ready);
	fake_adc_data(0x1234);
	held_off_at = 0;
	time_calls = 0;
}

static void test_ready(void) {
	uint16_t normal = 0, inverted = 0;

	reset(true);
	CHECK_INT(hal_adc_measure(0, &normal, &inverted), 0);
	CHECK_INT(normal, 0x234);
	CHECK_INT(inverted, 0x234);
}

static void test_timeout(void) {
	uint16_t normal = 0, inverted = 0;

	reset(false);
	CHECK_INT(hal_adc_measure_temperature(&normal, &inverted), -ETIMEDOUT);
}

static void test_held_off(void) {
	uint16_t normal = 0, inverted = 0;

	reset(false);
	held_off_at = 2; /* the first look's time: the wait's start is the first call */
	CHECK_INT(hal_adc_measure(9, &normal, &inverted), 0);
	CHECK_INT(normal, 0x234);
	CHECK_INT(inverted, 0x234);
}

int main(void) {
	CHECK_INT(hal_adc_init(), 0);
	test_ready();
	test_timeout();
	test_held_off();
	CHECK_INT(fake_adc_strays(), 0);
	return check_result("test_adc");
}
