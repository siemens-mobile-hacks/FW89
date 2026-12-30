/* SPDX-License-Identifier: MIT */
/*
 * hal/adc (hal/src/adc/adc.c) on a fake register file: the startup waits for the bandgap and
 * converter, a ready conversion returns data, and a stalled conversion times out. A thread
 * held off past the deadline still gets data if its conversion finished meanwhile.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/adc.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../lib/check.h"
#include "fake/fake_adc.h"

static uint64_t now_us;
/* The hal_time_us() call that comes back past the deadline, the conversion done meanwhile. */
static int held_off_at;
static int time_calls;
static unsigned int delay_count;
static struct {
	uint32_t us, analog, clk, ctrl;
} startup_delays[2];

uint64_t hal_time_us(void) {
	if (held_off_at != 0 && ++time_calls == held_off_at) {
		now_us += 1000000;
		fake_adc_ready(true);
	}
	return now_us += 10;
}

void hal_udelay(uint32_t us) {
	if (delay_count < sizeof(startup_delays) / sizeof(startup_delays[0])) {
		startup_delays[delay_count].us = us;
		startup_delays[delay_count].analog = ADC_ANA_CTRL;
		startup_delays[delay_count].clk = ADC_CLK;
		startup_delays[delay_count].ctrl = ADC_CTRL;
	}
	delay_count++;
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

static void test_init(void) {
	ADC_ANA_CTRL = ADC_ANA_CTRL_TX_DIS;
	CHECK_INT(hal_adc_init(), 0);
	CHECK_INT(delay_count, 2);
	CHECK_INT(startup_delays[0].us, 150);
	CHECK_INT(startup_delays[0].analog, ADC_ANA_CTRL_TX_DIS | ADC_ANA_CTRL_BG_PWUP);
	CHECK_INT(startup_delays[0].clk, 0);
	CHECK_INT(startup_delays[0].ctrl, 0);
	CHECK_INT(startup_delays[1].us, 40);
	CHECK_INT(startup_delays[1].analog, ADC_ANA_CTRL_TX_DIS | ADC_ANA_CTRL_BG_PWUP);
	CHECK_INT(startup_delays[1].clk, 0x0d04);
	CHECK_INT(startup_delays[1].ctrl, ADC_CTRL_ADCON);
	CHECK_INT(hal_adc_init(), 0);
	CHECK_INT(delay_count, 2);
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
	test_init();
	test_ready();
	test_timeout();
	test_held_off();
	CHECK_INT(fake_adc_strays(), 0);
	return check_result("test_adc");
}
