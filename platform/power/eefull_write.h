/* SPDX-License-Identifier: MIT */
/*
 * A new copy of an EEFULL block, the stock's way (doc/hw/eefull-write.md): the plan only, from
 * the region as it is; the port programs it (platform/gsm/siegsm_l1hw.c l1hw_cal_eefull_write()).
 * NSG partitions only (256 KiB, 32-byte entries; the EL71, E71 and S68), inline blocks only (at
 * most 0x200 bytes with the version byte). Nothing here writes.
 *
 * The record: a 32-byte entry (state, id − 5000, stored bytes, the external data's watermark)
 * directly below the partition's last record, the data in the 16-byte A halves of the segments
 * below it, ending at the entry. Every byte it takes is erased now, and every program the writer
 * makes only clears bits in A halves, so the 1 KiB program regions stay in control mode
 * (doc/hw/nor-flash.md fact 16).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define EEFULL_SEG        32u
#define EEFULL_INLINE_MAX 0x200u
#define EEFULL_MAX_SEGS   (EEFULL_INLINE_MAX / 16u)
/* Entry states as the stock programs them, low half-word of the entry's first word. */
#define EEFULL_STATE_ALLOC    0xFFFCu
#define EEFULL_STATE_WRITING  0xFFF0u
#define EEFULL_STATE_VALID    0xFFC0u
#define EEFULL_STATE_OBSOLETE 0xFF00u

struct eefull_plan {
	uint32_t entry;      /* the new entry, offset in the region */
	uint32_t old_entry;  /* the block's copy now, offset in the region */
	uint32_t data;       /* the new data's first segment, offset in the region */
	uint32_t segs;       /* data segments */
	uint32_t free_after; /* bytes left in the partition after it */
	uint8_t fields[12];  /* the entry's words at +4: id − 5000, stored bytes, watermark */
	uint8_t a_half[EEFULL_MAX_SEGS][16]; /* each data segment's A half, lowest segment first */
};

/*
 * The plan to write len bytes from src at offset of block id's data (after its version byte),
 * in region (the board's EEFULL, size bytes, readable). 0 with *plan filled, 1 when the block
 * already holds those bytes (nothing to write), -ENOENT (no valid copy), -EINVAL (a layout or
 * block this doesn't take: SG, external, two valid copies, an index it can't walk, the range
 * outside the block), -ENOSPC (no partition with room for it without the stock's clean-up).
 */
int eefull_plan(const uint8_t *region, uint32_t size, uint32_t id, uint32_t offset,
        const uint8_t *src, uint32_t len, struct eefull_plan *plan);

/* The writer's two operations, offsets in the region: a half-word with the single-word program
 * command, and an A half (or the entry's fields) with a buffered program. 0 or an error. */
struct eefull_ops {
	int (*word)(void *ctx, uint32_t off, uint16_t value);
	int (*program)(void *ctx, uint32_t off, const uint8_t *src, uint32_t len);
	void *ctx;
};

/*
 * Programs a plan in the stock's order (doc/hw/eefull-write.md fact 4): the new entry
 * allocated (0xFFFC), its fields, writing (0xFFF0), the data's A halves, valid (0xFFC0), then
 * the old copy obsolete (0xFF00). A cut anywhere leaves the old copy valid, or between the last
 * two both (eelite.c then takes the newer in one partition, the first partition's across two;
 * eefull_plan() refuses to write again until one is obsolete). Stops at the first error.
 */
int eefull_apply(const struct eefull_plan *plan, const struct eefull_ops *ops);
