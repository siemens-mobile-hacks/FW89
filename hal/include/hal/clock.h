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
	/* STM microseconds: from the call to the wait, the wait, and from the wake to the running
	   clock (hal_clock_run()). */
	uint32_t down_us;
	uint32_t wait_us;
	uint32_t up_us;
};

/*
 * Lowers the CPU clock to `level`, waits for an interrupt and restores the clock, with IRQ and
 * FIQ masked throughout: the interrupt is taken at the running clock (208 MHz, or the one set by
 * hal_clock_run()) once the caller unmasks. The level is relative to the AHB: one above the
 * running clock would raise it during the wait, so platform/cpu never asks for one. For the idle
 * thread, called with IRQ masked; expects hal_boot_early()'s clock state.
 */
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out);

/*
 * The running CPU clock: the CPU divider alone (CGU_CON2.CPU_DIV, clocks.md fact 16; the AHB, the
 * EBU and every peripheral clock stay), HAL_CLOCK_208M without a divider, HAL_CLOCK_104M / 2,
 * HAL_CLOCK_52M (and HAL_CLOCK_6M5, not a running level) / 4. hal_clock_wait() restores it after
 * each wait. Any context; IRQ and FIQ masked around the write.
 */
void hal_clock_run(enum hal_clock_level level);

/* The CPU clock of a level in Hz. */
uint32_t hal_clock_level_hz(enum hal_clock_level level);
