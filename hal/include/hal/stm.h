/* SPDX-License-Identifier: MIT */
/* System timer (STM): a free-running 1 MHz counter, set up by hal_boot_early(). */
#pragma once

#include <stdint.h>

/* Microseconds; wraps after about 71 minutes, so compare differences only. */
uint32_t hal_stm_us(void);
/* Microseconds, 56 bits: wraps after about 2,284 years. */
uint64_t hal_stm_us64(void);
