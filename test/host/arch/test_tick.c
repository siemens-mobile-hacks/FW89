/* SPDX-License-Identifier: MIT */
/*
 * The tick's arithmetic (os/nuttx/arch/pmb887x/pmb887x_tick.h) against the two explanations of
 * the owner's EL71 run (doc/hw/timers.md fact 9): GPTU0 counting 104 MHz, and a reload that
 * restores only T2A's low 16 bits. A minute of interrupts at each period must give 6000 ticks of
 * 10 ms; one tick per interrupt, the scheme before, gives what the hardware showed.
 */
#include <stdbool.h>
#include <stdint.h>

#include "../lib/check.h"
#include "pmb887x_tick.h"

#define USEC_PER_TICK 10000u
#define MINUTE_US     60000000u

/*
 * Interrupts every period_ns for a minute, skipping every skip-th one (0: none) as masked
 * interrupts do; the ticks must be the whole 10 ms periods up to the last interrupt taken.
 */
static void minute(uint64_t period_ns, uint32_t skip, uint32_t *irqs) {
	uint64_t next = USEC_PER_TICK, last_us = 0;
	uint32_t ticks = 0, n = 0;

	*irqs = 0;
	for (uint64_t t = period_ns; t / 1000 <= MINUTE_US; t += period_ns) {
		n++;
		if (skip && n % skip == 0)
			continue;
		(*irqs)++;
		last_us = t / 1000;
		ticks += tick_due(last_us, &next, USEC_PER_TICK);
	}
	CHECK_INT(ticks, last_us / USEC_PER_TICK);
	CHECK(ticks >= 5990 && ticks <= 6000);
}

static void test_measurement(void) {
	CHECK_INT(tick_gptu_hz(52000, 2000), 26000000);
	CHECK_INT(tick_gptu_hz(208000, 2000), 104000000);
	CHECK_INT(tick_gptu_hz(52003, 2001), 25988505);
	CHECK_INT(tick_gptu_hz(0, 2000), 0);
	CHECK_INT(tick_gptu_hz(52000, 0), 0);
	CHECK_INT(tick_gptu_hz(1000, 2000), 0);
	CHECK_INT(tick_gptu_hz(500000, 2000), 0);
	CHECK_INT(tick_counts(26000000, USEC_PER_TICK), 260000);
	CHECK_INT(tick_counts(104000000, USEC_PER_TICK), 1040000);
	CHECK_INT(tick_counts(TICK_GPTU_MAX_HZ, USEC_PER_TICK), 2080000);
}

static void test_ticks_follow_stm(void) {
	/* 104 MHz counted with the 26 MHz reload; the 16-bit reload of 0xFFFC0860 at 26 MHz. */
	const uint64_t periods_ns[] = {10000000, 2500000, 2438154, 40000000, 9999999, 10000001};
	uint32_t irqs;

	for (unsigned int i = 0; i < sizeof(periods_ns) / sizeof(periods_ns[0]); i++) {
		minute(periods_ns[i], 0, &irqs);
		minute(periods_ns[i], 7, &irqs);
	}
	/* One tick per interrupt, the scheme before: 4.0 and 4.1 times the 6000. */
	minute(2500000, 0, &irqs);
	CHECK_INT(irqs, 24000);
	minute(2438154, 0, &irqs);
	CHECK_INT(irqs, 24608);
}

static void test_catch_up(void) {
	uint64_t next = USEC_PER_TICK;

	CHECK_INT(tick_due(9999, &next, USEC_PER_TICK), 0);
	CHECK_INT(tick_due(10000, &next, USEC_PER_TICK), 1);
	CHECK_INT(tick_due(10001, &next, USEC_PER_TICK), 0);
	CHECK_INT(tick_due(55000, &next, USEC_PER_TICK), 4);
	CHECK_INT(next, 60000);
	CHECK_INT(tick_due(UINT64_C(1) << 33, &next, USEC_PER_TICK), 858988);
}

int main(void) {
	test_measurement();
	test_ticks_follow_stm();
	test_catch_up();
	return check_result("test_tick");
}
