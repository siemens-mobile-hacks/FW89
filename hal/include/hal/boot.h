/* SPDX-License-Identifier: MIT */
/* Early boot: watchdogs, clocks, flash timings and SDRAM (doc/architecture.md section 5). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* SDRAM as hal_boot_early() maps it: CS1 (doc/hw/ebu-sdram.md fact 1). */
#define HAL_SDRAM_BASE 0xA8000000u
#define HAL_SDRAM_SIZE 0x01000000u

/* Flags returned by hal_boot_early(). */
#define HAL_BOOT_SCU_WDT_ON (1u << 0) /* the SCU watchdog did not report itself disabled */
#define HAL_BOOT_RAM        (1u << 1) /* a RAM-boot image, started by the bsp's preloader */

/*
 * Called by head.S in SVC mode with IRQ and FIQ masked and a stack in SRAM. Switches the SCU
 * watchdog off, takes over the PMIC watchdog pin, copies .ramfunc to SRAM and, from there, brings
 * the clocks to 104 MHz, sets up the flash timings and SDRAM, then moves the CPU to 208 MHz.
 * Uses no .data or .bss, so it runs before SDRAM exists. Returns HAL_BOOT_* flags.
 */
uint32_t hal_boot_early(void);

/*
 * The OS layer's entry, provided by os/bare or the NuttX chip. head.S calls it after
 * hal_boot_early() with that function's flags. .data and .bss are not initialised yet.
 */
_Noreturn void fw89_os_start(uint32_t boot_flags);

/*
 * RAM boot: the console rate the preloader's USART0 ran at (boot.sh's --speed), so the console
 * keeps the host's rate after the clock switch. 0 in flash images.
 */
uint32_t hal_boot_console_baud(void);

/* RAM boot: how hal_boot_early() mapped the flash (hal/src/boot/ebu.c, doc/ramboot.md). */
enum hal_boot_flash_layout {
	HAL_FLASH_ONE_64 = 1, /* one 64 MiB window on CS0, as the boot ROM left it */
	HAL_FLASH_TWO_32,     /* 32 MiB on CS0 and 32 MiB on CS2 at +32 MiB */
	HAL_FLASH_CS2_NONE,   /* CS0 showed a 32 MiB die but CS2 no die of its own: 64 MiB on CS0 */
};
struct hal_boot_flash_probe {
	enum hal_boot_flash_layout layout;
	uint32_t low, high; /* the first sample's word at +0 and +32 MiB in CS0's 64 MiB window */
	uint32_t cs2;       /* the same word at +32 MiB with CS2 mapped there, else 0 */
};
const struct hal_boot_flash_probe *hal_boot_flash_probe(void);

/* 400 + the HW_DET_MOB_TYPE4..1 pins (doc/hw/boot-handover.md, "Hardware ID"). */
uint32_t hal_boot_hwid(void);

/* The mixed-signal domain's clock: the PLL (104 MHz) or the oscillator (26 MHz). */
void hal_clock_ms_pll(bool on);

/* Current clock frequencies in Hz, computed from the CGU registers. */
uint32_t hal_clock_cpu_hz(void);
uint32_t hal_clock_fpi1_hz(void);
