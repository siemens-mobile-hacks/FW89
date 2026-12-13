/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Pinned BSP loaders/preloader/src/sdram.c, 8 MiB only. AWIDTH is measured
 * on the device. PAGEM must equal AWIDTH and BANKM must be 23 - 2 - 19.
 * The guarded clock transition never writes the mode or timing registers. */
static inline bool s66_loader_timing(uint32_t timing) {
	uint32_t width = (timing >> 12) & 3;
	return timing == (0x0007CFFFu | (2u << 22) | (width << 12) | (width << 19));
}
