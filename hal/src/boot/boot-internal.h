/* SPDX-License-Identifier: MIT */
/* Steps of hal_boot_early(), in the order it calls them. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "../hal-internal.h"

/* Returns whether the watchdog reports itself disabled afterwards. */
bool hal_scu_wdt_disable(void);
void hal_stm_init(void);
void hal_pmic_wdt_start(void);
/* RAM boot: takes the PMIC watchdog over from the bsp's preloader, keeping the pin's level. */
void hal_pmic_wdt_take_over(void);
/* 104 MHz (doc/hw/clocks.md), then flash timings and SDRAM (doc/hw/ebu-sdram.md). */
HAL_RAMFUNC void hal_boot_clocks(void);
HAL_RAMFUNC void hal_boot_ebu(void);
/* Then the CPU and AHB to 208 MHz, the EBU staying at 104 MHz on the PLL. */
HAL_RAMFUNC void hal_boot_clock_208(void);
/* SDRAM self-refresh around a clock switch (RAM boot: the first, doc/ramboot.md; every boot: the
   208 MHz one). RAM boot then sets the flash windows. */
HAL_RAMFUNC void hal_boot_sdram_self_refresh(bool enter);
HAL_RAMFUNC void hal_boot_ebu_ram(void);
/* The restart's flash windows and RF_CLK (hal_scu_reset(), doc/hw/watchdog.md fact 29). */
HAL_RAMFUNC void hal_boot_ebu_restart(void);
#ifdef FW89_RAMBOOT
/*
 * The image's page CRCs (imgcheck.c): 'a' at the loader's clock, USART0 as the loader left it;
 * 'b' after the clock switch, USART0 set to baud first. Returns only if the image is intact.
 */
void hal_boot_image_check(char which, uint32_t baud);
#endif
/* flash_id.S: CFI Query, Read Identifier, Read Array on one die; nothing else. */
__attribute__((long_call)) uint64_t hal_boot_flash_id(uint32_t base);
/* flash_id.S: the IMEI's OTP bytes of one die (doc/hw/imei.md fact 13); amd 0 or 1. */
__attribute__((long_call)) uint64_t hal_boot_flash_otp(uint32_t base, uint32_t amd);
