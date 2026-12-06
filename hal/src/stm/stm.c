/* SPDX-License-Identifier: MIT */
#include <stdint.h>

#include <pmb887x.h>
#include <hal/stm.h>

#include "../boot/boot-internal.h"

/*
 * The stock firmware's STM_CLC = 0x001A1A14: 1 MHz with FPI2 on the oscillator or the PLL
 * (doc/hw/clocks.md fact 7). FW89 writes it before taking the PMIC watchdog, which needs the
 * timestamp; the stock writes it after SDRAM init. FPI2 stays on the oscillator, so the rate is
 * the same either way.
 */
#define STM_DIVIDER 26

void hal_stm_init(void) {
	STM_CLC = (STM_DIVIDER << STM_CLC_RMC2_SHIFT) | (STM_DIVIDER << MOD_CLC_RMC_SHIFT) |
	          MOD_CLC_SBWE | MOD_CLC_SPEN;
}

uint32_t hal_stm_us(void) {
	return STM_TIM0;
}

/* TIM6 reads counter bits 32..55 (the bsp's unit/stm/test.c), so no CAP latch is involved. */
uint64_t hal_stm_us64(void) {
	uint32_t hi, lo;

	do {
		hi = STM_TIM6;
		lo = STM_TIM0;
	} while (hi != STM_TIM6);
	return (uint64_t)hi << 32 | lo;
}
