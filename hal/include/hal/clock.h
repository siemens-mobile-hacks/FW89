/* SPDX-License-Identifier: MIT */
/* The CPU clock while waiting for an interrupt (doc/hw/clocks.md facts 13-19). */
#pragma once

#include <stdint.h>

enum hal_clock_level {
	/* AHB on the oscillator, CPU / 4, the EBU on the AHB, SDRAM in self-refresh (the stock's). */
	HAL_CLOCK_6M5,
	/* CPU / 4: the AHB, the EBU and SDRAM stay as they are. */
	HAL_CLOCK_52M,
	/* CPU / 2. */
	HAL_CLOCK_104M,
	/* The running clock (D65): a plain wait for interrupt. */
	HAL_CLOCK_208M,
	HAL_CLOCK_LEVELS
};

struct hal_clock_wait {
	/* The level used: HAL_CLOCK_6M5 becomes HAL_CLOCK_52M while a DMA channel runs. */
	enum hal_clock_level level;
	/* STM microseconds: from the call to the wait, the wait, and from the wake to 208 MHz. */
	uint32_t down_us;
	uint32_t wait_us;
	uint32_t up_us;
};

/*
 * Lowers the CPU clock to `level`, waits for an interrupt and restores the clock, with IRQ and
 * FIQ masked throughout: the interrupt is taken at 208 MHz once the caller unmasks. For the idle
 * thread, called with IRQ masked; expects hal_boot_early()'s clock state.
 */
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out);

/* The CPU clock of a level in Hz. */
uint32_t hal_clock_level_hz(enum hal_clock_level level);
