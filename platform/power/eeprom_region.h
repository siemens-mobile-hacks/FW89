/* SPDX-License-Identifier: MIT */
/*
 * Where this phone's EEPROM partitions are mapped: a region of the board's flash map on the
 * SGOLD2 phones, the board's own fields on the SGOLD ones, whose map comes from the flash
 * (doc/hw/sgold-flash.md).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>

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
