/* SPDX-License-Identifier: MIT */
/*
 * FW89's one kind of EEFULL write (D130, amended 2026-12-18; doc/hw/eefull-write.md): a new copy
 * of a block with a few bytes changed, the stock's way, planned and programmed by the sieeeprom
 * library (third_party/sieeeprom). FW89's policy on top:
 * - The ELKA layout only (EL71, E71, S68), and only blocks stored inline (at most 0x200 bytes).
 *   The record goes in the 16-byte A halves below its entry, so the 1 KiB program regions stay in
 *   control mode (doc/hw/nor-flash.md fact 16).
 * - Never a reclaim or a repair. When the stock would repair something first, or the record
 *   needs a reclaim, nothing is written; the stock does both at its next boot.
 * - The caller's window opens on the new record and the old copy's state word only.
 * The caller holds the flash (platform/gsm/siegsm_l1hw.c l1hw_cal_eefull_write()).
 */
#pragma once

#include <stdint.h>

/* The caller's flash operations, offsets in the region; 0 or the caller's own error code. */
struct eefull_ops {
	/* Opens the write window on [rec, rec + rec_len) and the 2-byte state word at state. */
	int (*open)(void *ctx, uint32_t rec, uint32_t rec_len, uint32_t state);
	/* A half-word with the single-word program command. */
	int (*word)(void *ctx, uint32_t off, uint16_t value);
	/* Up to 16 bytes inside one A half, with a buffered program. */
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
 * - -EINVAL: the SG layout, a block with data units, the range outside the block, bytes the
 *   record needs that aren't erased, or a region the stock's mount would change first.
 * - -ENOSPC: no room without the stock's reclaim.
 * - -EIO: an operation failed (its code in *op_err), or the read back differs.
 */
int eefull_write(const uint8_t *region, uint32_t size, uint32_t id, uint32_t offset,
        const uint8_t *src, uint32_t len, const struct eefull_ops *ops, int *op_err);
