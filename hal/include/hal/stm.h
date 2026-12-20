/* SPDX-License-Identifier: MIT */
/* System timer (STM): a free-running 1 MHz counter, set up by hal_boot_early(). */
#pragma once

#include <stdint.h>

/* Microseconds; wraps after about 71 minutes, so compare differences only. */
uint32_t hal_stm_us(void);
/* Microseconds, 56 bits: wraps after about 2,284 years. */
uint64_t hal_stm_us64(void);

/*
 * Both include the time the STM didn't count while the SCCU slept (hal/sccu.h): the oscillator it
 * counts is off then (doc/hw/clocks.md facts 43-44). The sleep adds it here, IRQ masked; the
 * total, for the console.
 */
void hal_stm_add_us(uint32_t us);
uint64_t hal_stm_added_us(void);
/* The STM's own count plus the added time, low word, for SRAM code that can't call
   hal_stm_us() (hal/wdt.h's hal_pmic_wdt_poll_sram()). */
extern volatile uint32_t hal_stm_offset_lo;
