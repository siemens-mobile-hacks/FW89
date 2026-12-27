/* SPDX-License-Identifier: MIT */
/* The updater's memory outside its link script, and what mem.c gives it. */
#pragma once

#include <stdint.h>

#include <board.h>

#define SDRAM_START 0xA8000000u
#define SDRAM_SIZE  FW89_BOARD_RAM_SIZE /* 16 MiB, the SGOLD's 8 MiB */
/* The update file, whole when it fits; then the request; .bss and the vectors' page (updater.ld). */
#define CACHE_START   SDRAM_START
#define CACHE_BYTES   (SDRAM_SIZE - 0x200000u)
#define REQUEST_START (CACHE_START + CACHE_BYTES)
#define VECTORS_VA    0xFFFF0000u
#define VECTORS_PA    (SDRAM_START + SDRAM_SIZE - 0x10000u)
/* The flash once more, cached and only for reading: a line is one burst. */
#define FLASH_CACHED 0x40000000u
#define FLASH_BYTES  0x04000000u

/* Flat, but for the vectors' MiB and the flash's second place: SDRAM and SRAM cached, all else (the
 * flash too: its command cycles) uncached and in order. Turns the MMU, the caches and the high
 * vectors on. */
void mmu_start(void);
