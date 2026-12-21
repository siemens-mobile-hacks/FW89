/* SPDX-License-Identifier: MIT */
/*
 * Finding a block in the stock EEPROM emulation's EELITE or EEFULL region, read only, through the
 * sieeeprom library (third_party/sieeeprom, its doc/format.md; D132). Both layouts: the SG one
 * (S75, S66: 128 KiB partitions, header at the start, 16-byte entries) and the NSG one (EL71, E71,
 * S68: 256 KiB, header at the end, 32-byte entries, small blocks and tails inline under their
 * entry). The copy found is the one the stock's mount keeps.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Read and retain only validated vibration curves at power initialization. */
void vibra_load(const uint8_t *region, uint32_t size);

#define EELITE_INLINE_MAX 16u

struct eelite_block {
	const uint8_t *data; /* in the partition, or inline_data */
	uint32_t size;
	uint8_t version;
	uint8_t inline_data[EELITE_INLINE_MAX];
};

/*
 * Looks for block id in region (the board's EELITE region, size bytes). Returns 0, -ENOENT
 * (no partition or no such block) or -EINVAL (a damaged index, or the block not found past
 * one). block->data points into the region, or at block->inline_data.
 */
int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *block);

/*
 * Like eelite_find(), but returns the block's data where it lies in the partition, or NULL when
 * the block is missing, damaged or not stored in one run (EELITE blocks always are). Uses no
 * memory but the stack and no libc: the bootcore's service hook calls it (bootsvc.c).
 */
const uint8_t *eelite_flat(const uint8_t *region, uint32_t size, uint32_t id, uint32_t *len);

/*
 * Copies EEFULL block id (5000 and up) from region (the board's EEFULL region) into buf: the data
 * after the block's version byte, *len bytes, and the version. Returns 0, -ENOENT, -EINVAL (a
 * damaged index) or -ENOSPC (more than max bytes). Never writes the partition.
 */
int eefull_read(const uint8_t *region, uint32_t size, uint32_t id, uint8_t *buf, uint32_t max,
        uint32_t *len, uint8_t *version);
