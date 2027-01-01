/* SPDX-License-Identifier: MIT */
/* Two optional device emergency numbers, EL71 A09C1A84; the same block on the SGOLD phones, S65 v58
 * A0C49614 (doc/gsm.md). */
#include <stdint.h>
#include <string.h>

#include <platform/board.h>
#include "../power/eelite.h"
#include "../power/eeprom_region.h"

#ifndef DEVICE_ECC_PTR
#define DEVICE_ECC_PTR(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif

bool platform_board_ecc(uint8_t records[4]) {
	struct eelite_block b;
	uint32_t start, size;

	if (!eeprom_region(true, &start, &size))
		return false;
	const bool held = eeprom_hold();
	const bool found = !eelite_find(DEVICE_ECC_PTR(start), size, 0x4a, &b) && b.version == 0 &&
	                   b.size == 4;
	if (found)
		memcpy(records, b.data, 4);
	eeprom_release(held, 0);
	return found;
}
