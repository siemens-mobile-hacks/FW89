/* SPDX-License-Identifier: MIT */
/* Steps of hal_boot_early(), in the order it calls them. */
#pragma once

#include <stdbool.h>

#include "../hal-internal.h"

/* Returns whether the watchdog reports itself disabled afterwards. */
bool hal_scu_wdt_disable(void);
void hal_stm_init(void);
void hal_pmic_wdt_start(void);
/* 104 MHz (doc/hw/clocks.md), then flash timings and SDRAM (doc/hw/ebu-sdram.md). */
HAL_RAMFUNC void hal_boot_clocks(void);
HAL_RAMFUNC void hal_boot_ebu(void);
