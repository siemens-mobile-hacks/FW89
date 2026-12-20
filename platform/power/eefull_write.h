/* SPDX-License-Identifier: MIT */
/*
 * FW89's one kind of EEFULL write (D130, amended 2026-12-18; D132, amended 2026-12-19;
 * doc/hw/eefull-write.md): a new copy of a block with a few bytes changed, the stock's way, planned
 * and programmed by the sieeeprom library (third_party/sieeeprom). FW89's policy on top:
 * - The ELKA layout (EL71, E71, S68): only blocks stored inline (at most 0x200 bytes). The record
 *   goes in the 16-byte A halves below its entry, so the 1 KiB program regions stay in control
 *   mode (doc/hw/nor-flash.md fact 16).
 * - The SG layout (S75): blocks of at most 0x200 bytes. The record is its 16-byte entry and its
 *   data packed at the partition's data end, programmed in the stock S75's pieces (facts 14-17).
 * - Never a reclaim or a repair. When the stock would repair something first, or the record
 *   needs a reclaim, nothing is written; the stock does both at its next boot.
 * - The caller's window opens on the new record and the old copy's state word only.
 * The caller holds the flash (platform/gsm/siegsm_l1hw.c l1hw_cal_eefull_write()).
 */
#pragma once

#include <stdint.h>

/* The window's ranges, offsets in the region: ELKA the record and the old state word; SG the
 * data, the entry and the old state word. */
#define EEFULL_WINDOW_MAX 3

struct eefull_range {
	uint32_t off, len;
};

/* The caller's flash operations, offsets in the region; 0 or the caller's own error code. */
struct eefull_ops {
	/* Opens the write window on n ranges (each inside one erase block). */
	int (*open)(void *ctx, const struct eefull_range *r, unsigned n);
	/* A half-word with the single-word program command (an ELKA state). */
	int (*word)(void *ctx, uint32_t off, uint16_t value);
	/* A buffered program: up to 16 bytes inside one A half (ELKA), up to 64 bytes inside one
	 * 64-byte write buffer (SG: the data's pieces, the entry, a state word). */
	int (*program)(void *ctx, uint32_t off, const uint8_t *src, uint32_t len);
	int (*close)(void *ctx);
	void *ctx;
};

/*
 * Writes len bytes from src at offset of block id's data (after its version byte) in region (the
 * board's EEFULL, size bytes, mapped). 0 when written and read back, 1 when the block already
 * holds them (nothing written).
 * Errors:
 * - -ENOENT: no valid copy.
 * - -EINVAL: no layout found, a block over 0x200 bytes or (ELKA) with data units, the range outside
 *   the block, bytes the record needs that aren't erased, or a region the stock's mount would
 *   change first.
 * - -ENOSPC: no room without the stock's reclaim.
 * - -EIO: an operation failed (its code in *op_err), or the read back differs.
 */
int eefull_write(const uint8_t *region, uint32_t size, uint32_t id, uint32_t offset,
        const uint8_t *src, uint32_t len, const struct eefull_ops *ops, int *op_err);
