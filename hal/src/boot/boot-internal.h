/* SPDX-License-Identifier: MIT */
/* Steps of hal_boot_early(), in the order it calls them. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/boot.h>

#include "../hal-internal.h"

/*
 * A board's flash timings and windows (doc/hw/ebu-sdram.md): hal_boot_early() copies its board's
 * into SRAM before the clock switch, as nothing may read the flash between that and the final
 * timings.
 */
struct hal_board_facts;

struct hal_boot_ebu {
	uint32_t flash_window; /* CS0's ADDRSEL, disabled */
	uint32_t async_buscon, async_busap;
	uint32_t burst_step1, burst_step2, burst_busap;
	uint32_t bfcon_step, bfcon;
	uint32_t rcr; /* the flash's read configuration register */
	bool spansion; /* rcr is the S29WS256N's configuration register (AMD commands) */
	bool cs2_burst; /* the second die reads in burst too, with its own rcr */
	bool async_only; /* no burst: the slowest asynchronous timing on every die */
	/* A second chip on CS2 the board always has (the S75), else 0: found at run time. */
	uint32_t flash2_window, flash2_buscon, flash2_busap;
	uint32_t reset_busap; /* hal_boot_ebu_restart() */
};
/* RAM boot: the phone's asynchronous windows; NULL for a board without a known EBU sequence. */
const struct hal_boot_ebu *hal_boot_ebu_for(const struct fw89_board *board);
/* Flash boot: the timings for the dies found (doc/hw/flash-chips.md, "Timings"). */
const struct hal_boot_ebu *hal_boot_ebu_select(const struct fw89_board *board,
                                               const struct hal_board_facts *facts);
uint32_t hal_boot_ebu_reset_busap(void);

#ifdef FW89_DIAG_132
struct hal_board_facts;
const struct fw89_board *hal_sgold_detect(struct hal_board_facts *facts);
HAL_RAMFUNC void hal_sgold_clocks(void);
bool hal_s66_ram_ready(const struct fw89_board *board, uint32_t *expected);
HAL_RAMFUNC void hal_s66_ram_clocks(uint32_t expected);
/* The stock S66's CS0 burst set-up for the dies found, NULL to stay asynchronous. */
const struct hal_boot_ebu *hal_sgold_flash(const struct hal_board_facts *facts);
HAL_RAMFUNC void hal_sgold_start(const struct hal_boot_ebu *flash);
HAL_RAMFUNC void hal_sgold_expand_ram(void);
#endif

/* Returns whether the watchdog reports itself disabled afterwards. */
bool hal_scu_wdt_disable(void);
void hal_stm_init(void);
void hal_pmic_wdt_start(void);
/* RAM boot: takes the PMIC watchdog over from the bsp's preloader, keeping the pin's level. */
void hal_pmic_wdt_take_over(void);
/* 104 MHz (doc/hw/clocks.md), then flash timings and SDRAM (doc/hw/ebu-sdram.md). */
HAL_RAMFUNC void hal_boot_clocks(void);
HAL_RAMFUNC void hal_boot_ebu(const struct hal_boot_ebu *e);
/* Then the CPU and AHB to 208 MHz, the EBU staying at 104 MHz on the PLL. */
HAL_RAMFUNC void hal_boot_clock_208(void);
/* SDRAM self-refresh around a clock switch (RAM boot: the first, doc/ramboot.md; every boot: the
   208 MHz one). RAM boot then sets the flash windows. */
HAL_RAMFUNC void hal_boot_sdram_self_refresh(bool enter);
HAL_RAMFUNC void hal_boot_ebu_ram(const struct hal_boot_ebu *e);
/* The restart's flash windows and RF_CLK (hal_scu_reset(), doc/hw/watchdog.md fact 29). */
HAL_RAMFUNC void hal_boot_ebu_restart(uint32_t busap);
/*
 * The stock's ID probe on every phone (doc/hw/nor-flash.md facts 22-26): the dies on CS0 (through
 * CS4 at 0xA0000000), CS2 (through CS6 at 0x90000000) and CS3 (at 0x80000000), each window 64 MiB
 * with the slowest timing, CS3 only after a die on CS2, and CS0's OTP (doc/hw/imei.md fact 13).
 * The bootcore's name and version bytes are read through CS4 on the way. The windows are as
 * before afterwards. Before any board-specific write, IRQ and FIQ masked; fetches nothing from the
 * flash itself.
 */
#define HAL_BOOT_BOOTCORE_PLACES 2
struct hal_boot_bootcore_raw {
	uint8_t name[HAL_BOOT_BOOTCORE_PLACES][8];    /* at 0x870 and 0xC70 */
	uint8_t version[HAL_BOOT_BOOTCORE_PLACES][4]; /* at 0x200 and 0x1200: version, "LS" */
};
HAL_RAMFUNC void hal_boot_flash_probe_ids(struct hal_boot_flash_id id[FW89_BOARD_FLASH_CS],
                                          struct hal_boot_bootcore_raw *bootcore);
/* hal/src/board/board_detect.c: the facts, the board they match, or "Invalid HW" and switch-off. */
const struct fw89_board *hal_board_detect(uint32_t console_baud);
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
