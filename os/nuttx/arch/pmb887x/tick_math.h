/* SPDX-License-Identifier: MIT */
/*
 * The tick's arithmetic without registers, for pmb887x_timer.c and test/host/arch/test_tick.c:
 * GPTU0 counts per tick from a measurement against STM, and the system ticks due at an interrupt
 * (doc/hw/timers.md facts 9-11).
 */
#ifndef PMB887X_TICK_MATH_H
#define PMB887X_TICK_MATH_H

#include <stdint.h>

/* The GPTU clocks a PMB8876 can have: the divided oscillator up to the 208 MHz AHB. */
#define TICK_GPTU_MIN_HZ 1000000u
#define TICK_GPTU_MAX_HZ 208000000u

/* `counts` GPTU0 counts in `us` STM microseconds; 0 when that is no plausible GPTU clock. */
static inline uint32_t tick_gptu_hz(uint32_t counts, uint32_t us) {
	if (us == 0)
		return 0;
	uint64_t hz = (uint64_t)counts * 1000000u / us;
	return hz >= TICK_GPTU_MIN_HZ && hz <= TICK_GPTU_MAX_HZ ? (uint32_t)hz : 0;
}

static inline uint32_t tick_counts(uint32_t gptu_hz, uint32_t usec_per_tick) {
	return (uint32_t)((uint64_t)gptu_hz * usec_per_tick / 1000000u);
}

/* System ticks due at STM time `now`; moves *next on by one tick period per tick. */
static inline uint32_t tick_due(uint64_t now, uint64_t *next, uint32_t usec_per_tick) {
	uint32_t due = 0;

	while (now >= *next) {
		*next += usec_per_tick;
		due++;
	}
	return due;
}

#endif
