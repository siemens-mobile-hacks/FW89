/* SPDX-License-Identifier: MIT */
#include <stdint.h>

#include <hal/board.h>
#include <hal/boot.h>
#include <hal/wdt.h>
#include <hal/usart.h>
#include <pmb887x.h>

#include "boot-internal.h"

/* Linker symbols: .ramfunc's place in SRAM and its load address in the image. */
extern uint32_t _sramfunc[], _eramfunc[], _framfunc[];

/* The OS layers' rate when the loader's isn't known (CONFIG_UART0_BAUD, os/bare's BAUD). */
#define CONSOLE_DEFAULT_BAUD 115200

/* Set before .bss is cleared, so it lives in SRAM. */
static uint32_t console_baud HAL_SRAM_NOINIT;

uint32_t hal_boot_console_baud(void) {
	return console_baud;
}

static void copy_ramfunc(void) {
	const volatile uint32_t *src = _framfunc;
	volatile uint32_t *dst = _sramfunc;

	while (dst < _eramfunc)
		*dst++ = *src++;
	/* The I-cache may hold lines for these SRAM addresses from before the jump. */
	__asm__ volatile("mcr p15, 0, %0, c7, c5, 0" : : "r"(0) : "memory");
}

#if !defined(FW89_SGOLD_ONLY) || defined(FW89_RAMBOOT)
#ifndef FW89_RAMBOOT
/* No flash fetch between the EBU clock switch and the final flash timings. */
static HAL_RAMFUNC void clocks_and_memory(const struct hal_boot_ebu *e) {
	hal_boot_clocks();
	hal_boot_ebu(e);
	hal_boot_clock_208();
}
#else
/*
 * The code runs from SDRAM, so the switch runs from SRAM with the SDRAM in self-refresh, as the
 * bsp's flasher89 does. The SDRAM controller keeps the preloader's settings; EBU_CON too, which
 * hal_boot_clocks()' handshake changes.
 */
static HAL_RAMFUNC void clocks_and_memory(const struct hal_boot_ebu *e) {
	uint32_t ebu_con = EBU_CON;

	hal_boot_sdram_self_refresh(true);
	hal_boot_clocks();
	EBU_CON = ebu_con;
	hal_boot_sdram_self_refresh(false);
	hal_boot_ebu_ram(e);
	hal_boot_clock_208();
}
#endif

/*
 * A stock that hands over (the memory-card boot) can leave a channel enabled behind a gated DMA
 * clock, which its own stop skips: it resumes, into the stock's buffer, once a driver enables the
 * controller (doc/hw/boot-handover.md fact 28). hal_boot_clocks() has ungated the clock.
 */
static void dma_stop(void) {
	if (CGU_CON3 & CGU_CON3_DMA_CLK_DISABLE)
		return;
	DMAC_CONFIG = 0;
	for (unsigned int ch = 0; ch < 8; ch++)
		DMAC_CH_CONFIG(ch) = 0;
	DMAC_TC_CLEAR = 0xFF;
	DMAC_ERR_CLEAR = 0xFF;
}

#endif

uint32_t hal_boot_early(void) {
	uint32_t flags = 0;

#ifdef FW89_DIAG_132
	/* Only the common SCU, watchdog and timer registers before family detection. */
	uint32_t chip = SCU_CHIPID & SCU_CHIPID_CHIPD;
	if (chip != SCU_CHIPID_CHIPD_PMB8875 && chip != SCU_CHIPID_CHIPD_PMB8876)
		hal_board_detect(0);
#endif
	if (!hal_scu_wdt_disable())
		flags |= HAL_BOOT_SCU_WDT_ON;
	hal_stm_init();
#ifdef FW89_RAMBOOT
	/* Registers and SRAM only up to the check: the PMIC watchdog is served during it. */
	hal_pmic_wdt_take_over();
	flags |= HAL_BOOT_RAM;
	console_baud = hal_usart0_console_baud();
	hal_boot_image_check('a', 0);
#else
	console_baud = 0;
	hal_pmic_wdt_start();
#endif
	copy_ramfunc();
	/* Which phone this is, before anything board-specific (D84); the board's flash timings then
	 * go to the SRAM stack, as nothing may read the flash or SDRAM during the clock switch. */
	const struct fw89_board *board = hal_board_detect(console_baud);
#ifdef FW89_DIAG_132
	if (board->chip == SCU_CHIPID_CHIPD_PMB8875) {
#ifdef FW89_S66_RAM
#ifdef FW89_SGOLD_ONLY
		if (board->ram_size > FW89_BOARD_RAM_SIZE)
			hal_sgold_expand_ram();
#endif
#ifdef FW89_S66_RAM_104
		uint32_t timing;
		if (!hal_s66_ram_ready(board, &timing)) {
			hal_usart0_puts("S66: unexpected cable clock or memory layout, stopping\r\n");
			hal_usart0_flush();
			hal_pmic_wdt_force_off(true);
		}
		if (timing)
			hal_s66_ram_clocks(timing);
		else {
			hal_usart0_puts("S66: keeping cable clock 26 MHz, no bus switch\r\n");
			hal_usart0_flush();
		}
#endif
		hal_boot_image_check('b', console_baud ? console_baud : CONSOLE_DEFAULT_BAUD);
#else
		hal_sgold_start();
#endif
		return flags;
	}
#endif
#if !defined(FW89_SGOLD_ONLY) || defined(FW89_RAMBOOT)
	struct hal_boot_ebu ebu = *hal_boot_ebu_for(board);
#ifndef FW89_RAMBOOT
	/* S68 v31 and v52 use the S75 Intel timings for this exact pair (board-s68.md). */
	const struct hal_boot_flash_id *die = hal_board_facts()->die;
	if (board->phone == FW89_PHONE_S68 && die[0].vendor == 0x0089 &&
	    die[0].device == 0x880D && die[1].vendor == 0x0089 && die[1].device == 0x881C)
		ebu = *hal_boot_intel_pair();

	/* Board matching verified both extended IDs. See doc/hw/s75-flash-boot.md. */
	if (board->phone == FW89_PHONE_S75 && die[0].cmdset == 2) {
		ebu.spansion = true;
		ebu.async_busap = 0x85B15222u;
		ebu.burst_busap = 0x875A1222u;
		ebu.rcr = 0x1FCBu;
		ebu.flash2_buscon = ebu.async_buscon;
		ebu.flash2_busap = ebu.async_busap;
	}
#endif
	clocks_and_memory(&ebu);
	dma_stop();
#endif
#ifdef FW89_RAMBOOT
	hal_boot_image_check('b', console_baud ? console_baud : CONSOLE_DEFAULT_BAUD);
#endif
	return flags;
}
