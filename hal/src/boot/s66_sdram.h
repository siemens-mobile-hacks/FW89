/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* CS1 as the loader sets it up for the SDRAM it measured. */
#define S66_RAM_WINDOW_8M  0xA8000041u
#define S66_RAM_WINDOW_16M 0xA8000031u

static inline __attribute__((always_inline)) bool s66_ram_window(uint32_t addrsel) {
	return addrsel == S66_RAM_WINDOW_8M || addrsel == S66_RAM_WINDOW_16M;
}

/* Pinned BSP loaders/preloader/src/sdram.c, 8 or 16 MiB. AWIDTH is measured
 * on the device. PAGEM must equal AWIDTH, and BANKM the window's address bits - 2 - 19.
 * The guarded clock transition never writes the mode or timing registers. */
static inline bool s66_loader_timing(uint32_t timing, uint32_t addrsel) {
	uint32_t width = (timing >> 12) & 3, bankm = addrsel == S66_RAM_WINDOW_16M ? 3 : 2;
	return timing == (0x0007CFFFu | (bankm << 22) | (width << 12) | (width << 19));
}

/* Flash boot: the stock's size probe and its two SDRAM types (doc/hw/sgold-startup.md, step 5). */
#define S66_SDRMCON_TIMING 0x20050070u
#define S66_SDRMCON_16M    0x00D02000u /* AWIDTH 2, PAGEM 2, BANKM 3 */
#define S66_SDRMCON_8M     0x00881000u /* AWIDTH 1, PAGEM 1, BANKM 2 */
#define S66_ADDRSEL_16M    0xA8000030u
#define S66_ADDRSEL_8M     0xA8000040u
#define S66_PROBE_NEAR     0x5555u /* halfword at the base */
#define S66_PROBE_FAR      0xCAFEu /* halfword at base + S66_PROBE_FAR_AT */
#define S66_PROBE_FAR_AT   0x200u

struct s66_sdram {
	uint32_t sdrmcon, addrsel;
};

/* With the 16 MiB type programmed, a part with fewer column bits folds the far write onto the
 * base: near is what the base reads back afterwards. */
static inline __attribute__((always_inline)) struct s66_sdram s66_sdram_type(uint16_t near) {
	if (near == S66_PROBE_NEAR)
		return (struct s66_sdram){S66_SDRMCON_TIMING | S66_SDRMCON_16M, S66_ADDRSEL_16M};
	return (struct s66_sdram){S66_SDRMCON_TIMING | S66_SDRMCON_8M, S66_ADDRSEL_8M};
}
