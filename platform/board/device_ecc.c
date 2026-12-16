/* SPDX-License-Identifier: MIT */
/* Two optional device emergency numbers, EL71 A09C1A84. */
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <platform/board.h>
#include "../power/eelite.h"

#ifndef DEVICE_ECC_PTR
#define DEVICE_ECC_PTR(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif

bool platform_board_ecc(uint8_t records[4]) {
	const struct fw89_board *board = fw89_board();
	for (size_t i = 0; i < board->region_count; i++) {
		const struct fw89_board_region *r = &board->regions[i];
		struct eelite_block b;

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		if (eelite_find(DEVICE_ECC_PTR(r->start), r->size, 0x4a, &b) || b.version != 0 || b.size != 4)
			return false;
		memcpy(records, b.data, 4);
		return true;
	}
	return false;
}
