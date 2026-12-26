/* SPDX-License-Identifier: MIT */
/*
 * The apps area (D111): the flash spans where installed packages run in place. The board code
 * knows them: on the NewSGold, what lies between the image's end and /data, whose start
 * the user chooses (D154); on the SGOLD, the free stock space of the phone's layout, and what
 * FW89's own disk leaves of its last run. A RAM boot has none (its core is not the one packages are
 * linked to): there they only run from memory.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APPS_AREA_MAX_SPANS 4

struct apps_span {
	uint32_t start; /* CPU address, an erase block boundary */
	uint32_t size;  /* a multiple of block */
	uint32_t block; /* erase unit in this span, bytes */
};

/* Fills out[] with the spans in address order and returns how many (0: no apps area). */
unsigned apps_area_spans(struct apps_span *out, unsigned max);
/* A PC's apps file covers the area at least up to here: the smallest area's end. */
uint32_t apps_area_flashed_end(void);

/*
 * The spans cut at the flash's read-while-write partitions, for the store. A piece whose
 * partition is all apps area is writable at run time. One whose partition also holds something
 * FW89 reads while it runs (fw, the image's tail, EELITE) is not: a program there would turn
 * those reads into status reads; the flasher fills it. A partition that also holds
 * something another writer changes (/data, a stock volume) is left out: its writes would stall
 * code running from the apps area. Adjacent pieces of one kind are merged.
 */
#define APPS_AREA_MAX_PIECES 8

struct apps_piece {
	uint32_t start, size, block;
	bool writable;
};

unsigned apps_area_pieces(struct apps_piece *out, unsigned max);

/*
 * The installer's writes (D111): only to a writable piece, one erase block at a time with the
 * NOR driver's window opened for that block alone, serialized with the other flash writers.
 * Not in the SDK's export table: no package can call them. 0 or a negative errno.
 */
int apps_area_program(uint32_t addr, const void *src, size_t len);
int apps_area_erase(uint32_t addr);

/* The chip's blank check of the erase block at ADDR (doc/hw/nor-flash.md fact 38): 1 completely
 * erased, 0 not, or a negative errno, also on a chip without the check. */
int apps_area_blank(uint32_t addr);

/* The typical times of the chip under the apps area (its CFI table), for an install's progress:
 * a block erase in ms and a full write buffer of BUFFER bytes in us. 0, or -ENODEV. */
int apps_area_times(uint32_t *erase_ms, uint32_t *buffer_us, uint32_t *buffer);
