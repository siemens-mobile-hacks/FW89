/* SPDX-License-Identifier: MIT */
/*
 * NuttX's ARM926 range clean (arch/arm/src/arm/arm_cache.S) leaves the cleaned lines in the
 * write buffer; a DMA master reading memory needs them drained first (S0.1, section 5).
 */
#include <nuttx/config.h>

#include <stdint.h>

#include <nuttx/cache.h>

#include "chip.h"

void pmb887x_dcache_clean(uintptr_t start, uintptr_t end) {
	up_clean_dcache(start, end);
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}
