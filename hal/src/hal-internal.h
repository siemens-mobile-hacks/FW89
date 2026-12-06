/* SPDX-License-Identifier: MIT */
/* Placement attributes for hal/ sources. Not part of the HAL API. */
#pragma once

/*
 * Code that runs from internal SRAM (doc/architecture.md section 4, "Memory map at run time"):
 * linked into .ramfunc, which hal_boot_early() copies from flash before it calls anything there.
 * SRAM and flash are too far apart for BL, so the attribute belongs on the declaration too.
 * Helpers a ramfunc calls must be ramfuncs themselves or always_inline.
 */
#define HAL_RAMFUNC __attribute__((section(".ramfunc"), noinline, long_call))

/*
 * Variables in SRAM that work before SDRAM is set up and keep their value afterwards. Nothing
 * initialises the section: the owner of each variable assigns it before reading it.
 */
#define HAL_SRAM_NOINIT __attribute__((section(".sram_noinit")))

#define HAL_ALWAYS_INLINE inline __attribute__((always_inline))
