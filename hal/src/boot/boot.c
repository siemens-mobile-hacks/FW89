/* SPDX-License-Identifier: MIT */
#include <stdint.h>

#include <hal/boot.h>

#include "boot-internal.h"

/* Linker symbols: .ramfunc's place in SRAM and its load address in flash. */
extern uint32_t _sramfunc[], _eramfunc[], _framfunc[];

static void copy_ramfunc(void) {
	const volatile uint32_t *src = _framfunc;
	volatile uint32_t *dst = _sramfunc;

	while (dst < _eramfunc)
		*dst++ = *src++;
	/* The I-cache may hold lines for these SRAM addresses from before the jump. */
	__asm__ volatile("mcr p15, 0, %0, c7, c5, 0" : : "r"(0) : "memory");
}

/* No flash fetch between the EBU clock switch and the final flash timings. */
static HAL_RAMFUNC void clocks_and_memory(void) {
	hal_boot_clocks();
	hal_boot_ebu();
}

uint32_t hal_boot_early(void) {
	uint32_t flags = 0;

	if (!hal_scu_wdt_disable())
		flags |= HAL_BOOT_SCU_WDT_ON;
	hal_stm_init();
	hal_pmic_wdt_start();
	copy_ramfunc();
	clocks_and_memory();
	return flags;
}
