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
enum hal_boot_flash_basis {
	HAL_FLASH_BY_BOARD = 1, /* the S75: two chips, fixed */
	HAL_FLASH_BY_ID,        /* the dies' CFI sizes */
	HAL_FLASH_BY_READS,     /* the IDs gave no answer: samples of the two halves compared */
};
/* One die's answer to the read-only ID probe (D38 amended 2026-12-10). */
struct hal_boot_flash_id {
	uint16_t vendor, device; /* Read Identifier, or AMD's autoselect; 0 for other command sets */
	uint16_t device2;        /* AMD: autoselect word 0x0E (0x2230 on the S29WS256N); else 0 */
	uint16_t cmdset;         /* CFI primary command set */
	uint8_t size_log2;       /* CFI device size in bytes, log2; 0: no CFI answer */
};
struct hal_boot_flash_probe {
	enum hal_boot_flash_layout layout;
	enum hal_boot_flash_basis basis;
	uint32_t low, high; /* the first sample's word at +0 and +32 MiB in CS0's 64 MiB window */
	uint32_t cs2;       /* the same word at +32 MiB with CS2 mapped there, else 0 */
	struct hal_boot_flash_id id[2]; /* the dies on CS0 and CS2 */
};
const struct hal_boot_flash_probe *hal_boot_flash_probe(void);

/* Every image: the IMEI's 8 bytes from the OTP of CS0's die, read once by hal_boot_early()
 * (doc/hw/imei.md fact 13). */
enum hal_boot_otp_source {
	HAL_BOOT_OTP_NOT_READ, /* no CFI answer on CS0, or a command set without an OTP read */
	HAL_BOOT_OTP_INTEL,    /* PR1, words 0x8A-0x8D in CFI Query mode */
	HAL_BOOT_OTP_AMD,      /* the Secured Silicon sector, bytes 0x100-0x107 */
};
struct hal_boot_otp {
	uint8_t source;  /* enum hal_boot_otp_source */
	uint16_t cmdset; /* CS0's CFI primary command set; 0 without an answer */
	uint8_t bytes[8];
};
const struct hal_boot_otp *hal_boot_otp(void);

/* The HW_DET_MOB_TYPE4..1 pins as bits 3..0, read the stock's way (doc/hw/boot-handover.md,
 * "Hardware ID", facts 22-25), and 400 + those bits: the SGOLD2's numbering. */
uint32_t hal_boot_straps(void);
uint32_t hal_boot_hwid(void);

/* The mixed-signal domain's clock: the PLL (104 MHz) or the oscillator (26 MHz). */
void hal_clock_ms_pll(bool on);

/* Current clock frequencies in Hz, computed from the CGU registers. */
uint32_t hal_clock_cpu_hz(void);
uint32_t hal_clock_ahb_hz(void);
uint32_t hal_clock_fpi1_hz(void);
