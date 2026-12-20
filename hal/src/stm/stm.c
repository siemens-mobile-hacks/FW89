/* SPDX-License-Identifier: MIT */
#include <stdint.h>

#include <pmb887x.h>
#include <hal/stm.h>

#include "../boot/boot-internal.h"
#include "../hal-internal.h"

/*
 * The stock firmware's STM_CLC = 0x001A1A14: 1 MHz with FPI2 on the oscillator or the PLL
 * (doc/hw/clocks.md fact 7). FW89 writes it before taking the PMIC watchdog, which needs the
 * timestamp; the stock writes it after SDRAM init. FPI2 stays on the oscillator, so the rate is
 * the same either way.
 */
#define STM_DIVIDER 26

/* Read from hal_boot_early() on, before .bss is cleared and SDRAM works: SRAM, zeroed by
   hal_stm_init(). */
static uint64_t offset HAL_SRAM_NOINIT;
volatile uint32_t hal_stm_offset_lo HAL_SRAM_NOINIT;

void hal_stm_init(void) {
	STM_CLC = (STM_DIVIDER << STM_CLC_RMC2_SHIFT) | (STM_DIVIDER << MOD_CLC_RMC_SHIFT) |
	          MOD_CLC_SBWE | MOD_CLC_SPEN;
	offset = 0;
	hal_stm_offset_lo = 0;
}

void hal_stm_add_us(uint32_t us) {
	offset += us;
	hal_stm_offset_lo = (uint32_t)offset;
}

uint64_t hal_stm_added_us(void) {
	return offset;
}

uint32_t hal_stm_us(void) {
	return STM_TIM0 + hal_stm_offset_lo;
}

/* TIM6 reads counter bits 32..55 (the bsp's unit/stm/test.c), so no CAP latch is involved. */
uint64_t hal_stm_us64(void) {
	uint32_t hi, lo;

	do {
		hi = STM_TIM6;
		lo = STM_TIM0;
	} while (hi != STM_TIM6);
	return ((uint64_t)hi << 32 | lo) + offset;
}
