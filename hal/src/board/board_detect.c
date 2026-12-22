/* SPDX-License-Identifier: MIT */
/*
 * Board detection (D84), run by hal_boot_early() after the PMIC watchdog is served and before any
 * board-specific write: SCU_CHIPID, the stock's flash ID probe on CS0, CS2 and CS3, the HW_DET
 * straps and the bootcore, all read-only and the same on every phone. Without exactly one board
 * of the image matching all four, the phone prints what it found and switches itself off, as the
 * stock stops on "Invalid HW".
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/board.h>
#include <hal/boot.h>
#include <hal/usart.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "../boot/boot-internal.h"

/* The OS layers' rate when the loader's isn't known (CONFIG_UART0_BAUD, os/bare's BAUD). */
#define CONSOLE_DEFAULT_BAUD 115200

/* Set before .data and .bss exist, so it lives in SRAM. */
static struct hal_board_facts facts HAL_SRAM_NOINIT;

const struct hal_board_facts *hal_board_facts(void) {
	return &facts;
}

static bool bootcore_char(uint8_t c) {
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z');
}

/* "BC" and 2-6 of [0-9A-Z], NUL-padded to 8: tools/fw89img's readBootcore(). */
static void parse_bootcore(const struct hal_boot_bootcore_raw *raw) {
	facts.bootcore[0] = 0;
	facts.bootcore_version_found = false;
	facts.bootcore_version = 0;
	for (unsigned int i = 0; i < HAL_BOOT_BOOTCORE_PLACES && !facts.bootcore[0]; i++) {
		const uint8_t *n = raw->name[i];
		unsigned int len = 0;

		while (len < 8 && n[len] && bootcore_char(n[len]))
			len++;
		bool padded = true;
		for (unsigned int k = len; k < 8; k++)
			padded = padded && n[k] == 0;
		if (n[0] != 'B' || n[1] != 'C' || len < 4 || !padded)
			continue;
		for (unsigned int k = 0; k <= 8; k++)
			facts.bootcore[k] = k < len ? (char)n[k] : 0;
	}
	for (unsigned int i = 0; i < HAL_BOOT_BOOTCORE_PLACES; i++) {
		const uint8_t *v = raw->version[i];

		if (v[2] == 'L' && v[3] == 'S') {
			facts.bootcore_version = (uint16_t)(v[0] | v[1] << 8);
			facts.bootcore_version_found = true;
			break;
		}
	}
}

static bool chip_known(uint16_t chip) {
	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++)
		if (fw89_boards[i].chip == chip)
			return true;
	return false;
}

static void stop(uint32_t console_baud, unsigned int matches) {
	char line[160];

	hal_usart0_init(console_baud ? console_baud : CONSOLE_DEFAULT_BAUD);
	hal_usart0_puts("\r\nFW89 " FW89_IMAGE_ID ": Invalid HW: ");
	hal_usart0_puts(matches ? "several boards match: " : "no board matches: ");
	hal_board_facts_text(&facts, line, sizeof(line));
	hal_usart0_puts(line);
	hal_usart0_puts("; switching the phone off\r\n");
	hal_usart0_flush();
	hal_pmic_wdt_force_off(true);
}

const struct fw89_board *hal_board_detect(uint32_t console_baud) {
	struct hal_boot_bootcore_raw raw;
	uint32_t chipid = SCU_CHIPID;
	unsigned int matches;

	facts.chip = (uint16_t)(chipid & SCU_CHIPID_CHIPD);
	facts.chip_rev = (uint8_t)(chipid & SCU_CHIPID_CHREV);
	facts.probed = false;
	facts.straps = 0;
	facts.straps_raw = 0;
	facts.model[0] = 0;
	facts.bootcore[0] = 0;
	facts.bootcore_version_found = false;
	for (unsigned int cs = 0; cs < FW89_BOARD_FLASH_CS; cs++)
		facts.die[cs].size_log2 = 0;
	/* The probe and the straps are the SGOLD2's; another chip gets no further. */
#ifdef FW89_DIAG_132
	if (facts.chip == SCU_CHIPID_CHIPD_PMB8875) {
		hal_boot_flash_probe_ids(facts.die, &raw);
		parse_bootcore(&raw);
		facts.probed = true;
		const struct fw89_board *sgold = hal_sgold_detect(&facts);
		if (!sgold)
			stop(console_baud, 0);
		fw89_board_set(sgold);
		return sgold;
	}
#endif
#if defined(FW89_S66_RAM) || defined(FW89_SGOLD_ONLY)
	stop(console_baud, 0);
#endif
	if (chip_known(facts.chip)) {
		hal_boot_flash_probe_ids(facts.die, &raw);
		facts.straps = (uint8_t)hal_boot_straps();
		parse_bootcore(&raw);
		facts.probed = true;
	}

	const struct fw89_board *board =
	        hal_board_match(&facts, fw89_boards, FW89_IMAGE_BOARDS, &matches);
	if (!board)
		stop(console_baud, matches);
	fw89_board_set(board);
#ifdef FW89_GPIO_SERIAL_EN
	/* S75v40 A01CBADC sets the accessory switch before PMIC startup. */
	if (fw89_board_is(FW89_PHONE_S75))
		GPIO_PIN(FW89_GPIO_SERIAL_EN) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH;
#endif
	return board;
}
