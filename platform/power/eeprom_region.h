/* SPDX-License-Identifier: MIT */
/*
 * Where this phone's EEPROM partitions are mapped: a region of the board's flash map on the
 * SGOLD2 phones, the board's own fields on the SGOLD ones, whose map comes from the flash
 * (doc/hw/sgold-flash.md).
 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <platform/flashmap.h>

#define SGOLD_EELITE_BYTES 0x20000u
#define SGOLD_EEFULL_BYTES 0x40000u

static inline bool eeprom_region(bool lite, uint32_t *start, uint32_t *size) {
	const struct fw89_board *b = fw89_board();

	for (size_t i = 0; b && i < b->region_count; i++) {
		if (strcmp(b->regions[i].name, lite ? "EELITE" : "EEFULL") == 0) {
			*start = b->regions[i].start;
			*size = b->regions[i].size;
			return true;
		}
	}
	*start = b ? (lite ? b->eelite : b->eefull) : 0;
	*size = lite ? SGOLD_EELITE_BYTES : SGOLD_EEFULL_BYTES;
	return *start != 0;
}

/*
 * Around every read once the storage is up: the chip answers with its status instead of the data
 * while it erases or programs in the same read-while-write partition, and EEFULL shares one with
 * the end of the data region, EELITE on SGOLD layouts B one with the disk and the apps area. The
 * hold keeps every erase and program out. Threads only, not with the flash held already.
 *
 * False: nothing is held. Nothing writes before the storage is up and at the switch-off, but an
 * operation that timed out may still run.
 */
static inline bool eeprom_hold(void) {
	return flashmap_apps_hold(true);
}

/* Ends the hold. The read's result, or -EAGAIN for one that failed without it: a second try may
 * find the block. */
static inline int eeprom_release(bool held, int ret) {
	if (held)
		flashmap_apps_hold(false);
	return ret != 0 && !held ? -EAGAIN : ret;
}
