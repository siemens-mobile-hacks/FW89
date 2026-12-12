/* SPDX-License-Identifier: MIT */
/*
 * hal/adc (hal/src/adc/adc.c) on a fake register file: a conversion that is ready returns its
 * data, one that never ends times out, and a thread held off past the deadline while the
 * conversion finished still gets the data instead of -ETIMEDOUT.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/adc.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../lib/check.h"

static uint32_t adc[0x100 / 4];
static uint32_t other_mmio;
static uint64_t now_us;
/* The hal_time_us() call that comes back past the deadline, the conversion done meanwhile. */
static int held_off_at;
static int time_calls;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr >= ADC_BASE && addr < ADC_BASE + sizeof(adc))
		return &adc[(addr - ADC_BASE) / 4];
	return &other_mmio;
}

uint64_t hal_time_us(void) {
	if (held_off_at != 0 && ++time_calls == held_off_at) {
		now_us += 1000000;
		ADC_STAT = ADC_STAT_READY;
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

static void reset(uint32_t stat) {
	ADC_STAT = stat;
	ADC_DATA(0) = 0x1234;
	held_off_at = 0;
	time_calls = 0;
}

static void test_ready(void) {
	uint16_t normal = 0, inverted = 0;

	reset(ADC_STAT_READY);
	CHECK_INT(hal_adc_measure(0, &normal, &inverted), 0);
	CHECK_INT(normal, 0x234);
	CHECK_INT(inverted, 0x234);
}

static void test_timeout(void) {
	uint16_t normal = 0, inverted = 0;

	reset(0);
	CHECK_INT(hal_adc_measure_temperature(&normal, &inverted), -ETIMEDOUT);
}

static void test_held_off(void) {
	uint16_t normal = 0, inverted = 0;

	reset(0);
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
	return check_result("test_adc");
}
