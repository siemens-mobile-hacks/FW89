/* SPDX-License-Identifier: MIT */
/*
 * Which phone this is (D84): hal_boot_early() reads four facts before any board-specific
 * register write and picks the one board descriptor of the image (<board.h>, fw89_boards[]) that
 * they all match; fw89_board() returns it from then on. Without exactly one match it prints the
 * facts and switches the phone off, as the stock firmware stops on "Invalid HW".
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/boot.h>

/* What hal_boot_early() found. */
struct hal_board_facts {
	uint16_t chip;     /* SCU_CHIPID's CHIPD field: 0x1B00 the PMB8876 (SGOLD2) */
	uint8_t chip_rev;  /* its CHREV field */
	bool probed;       /* false: no board of the image has this chip, nothing else was read */
	struct hal_boot_flash_id die[FW89_BOARD_FLASH_CS]; /* the ID probe on CS0, CS2, CS3 */
	uint8_t straps;    /* HW_DET_MOB_TYPE4..1, MOB_TYPE1 as bit 0; SGOLD: all eight */
	uint8_t straps_raw; /* SGOLD: the pins before the stock's setup, for the report only */
	char model[9];     /* SGOLD: the bootcore's model at A0000210, "" if none */
	char bootcore[9];  /* the bootcore's name, "" if none was found */
	uint16_t bootcore_version;
	bool bootcore_version_found;
};

/* The chip's unique ID, three registers. */
void hal_board_chip_uid(uint32_t uid[3]);

/* Why a board doesn't match (bits). */
#define HAL_BOARD_WRONG_CHIP     (1u << 0)
#define HAL_BOARD_WRONG_FLASH    (1u << 1)
#define HAL_BOARD_WRONG_HWID     (1u << 2)
#define HAL_BOARD_WRONG_BOOTCORE (1u << 3)

/* The hardware ID in FW89's numbering, 400 + the straps on the SGOLD2 (doc/hw/boot-handover.md,
 * "Hardware ID"); 0 on a chip whose numbering FW89 doesn't know. */
uint16_t hal_board_hwid(const struct hal_board_facts *f);

/* 0 if board matches every fact, else HAL_BOARD_WRONG_* bits. */
unsigned int hal_board_check(const struct hal_board_facts *f, const struct fw89_board *board);

/* The one board of boards[0..n) that matches; NULL when none or several do (*matches: how many). */
const struct fw89_board *hal_board_match(const struct hal_board_facts *f,
                                         const struct fw89_board *boards, size_t n,
                                         unsigned int *matches);

/* The facts as one line without a newline, e.g. "chip 1b00 rev 13, flash cs0 0089:880d 32M
 * cs2 0089:881c 32M cs3 none, hwid 400, bootcore BC75 0202"; truncated to size. Returns the
 * length it needed. */
size_t hal_board_facts_text(const struct hal_board_facts *f, char *buf, size_t size);

/* The flash timings for the dies found (doc/hw/flash-chips.md, "Timings"). */
enum hal_flash_timing {
	HAL_FLASH_ASYNC,             /* the slowest asynchronous timing, no burst: any die FW89 drives */
	HAL_FLASH_SINGLE_BURST,      /* one 64 MiB Intel/ST die: the phone's stock's burst timing */
	HAL_FLASH_INTEL_PAIR,        /* 880D, then 881C or 8819 on CS2 (asynchronous) */
	HAL_FLASH_INTEL_PAIR_BURST,  /* 880D on CS0 and CS2, both burst */
	HAL_FLASH_SPANSION_PAIR,     /* two S29WS256N, both burst */
};
enum hal_flash_timing hal_board_flash_timing(const struct hal_board_facts *f);

/* What hal_boot_early() found on this phone. */
const struct hal_board_facts *hal_board_facts(void);
