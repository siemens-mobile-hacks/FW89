/* SPDX-License-Identifier: MIT */
/*
 * Finding a block in the stock EEPROM emulation's EELITE partition, read only
 * (doc/hw/battery.md, "EELITE"). Both layouts: the SG one (S75: 128 KiB, header at the start,
 * 16-byte index entries) and the NSG one (EL71: 256 KiB, header at the end, 32-byte entries,
 * blocks up to 16 bytes stored inline in strided chunks).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define EELITE_INLINE_MAX 16u

struct eelite_block {
	const uint8_t *data; /* in the partition, or inline_data */
	uint32_t size;
	uint8_t version;
	uint8_t inline_data[EELITE_INLINE_MAX];
};

/*
 * Looks for block id in region (the board's EELITE region, size bytes). Returns 0, -ENOENT
 * (no partition or no such block) or -EINVAL (a damaged index).
 */
int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *block);
