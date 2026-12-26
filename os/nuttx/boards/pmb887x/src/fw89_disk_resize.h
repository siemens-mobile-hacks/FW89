/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

#include <nuttx/mtd/mtd.h>

/*
 * Moves FW89's own disk off erase blocks, or onto more, without losing what is on it (D155). The
 * volume isn't mounted meanwhile. Of the device's COUNT blocks, those from FIRST on, N of them, go
 * or come, in partitions of PER blocks: the border always lies between two partitions.
 *
 * A cut of power at any point leaves the whole volume, with the border where it was or at a
 * partition already done, and at most one block that sieffs has to finish in its mount.
 */
struct disk_resize {
	struct mtd_dev_s *mtd;
	uint32_t block;  /* bytes */
	uint32_t header; /* the offset of a block's header */
	unsigned count, first, n, per;
};

/* How many more empty blocks the rest of the disk needs before disk_shrink(), 0 for none, or a
 * negative errno. *USED: how many blocks have to be moved. */
int disk_shrink_needs(const struct disk_resize *d, unsigned *used);
int disk_shrink(const struct disk_resize *d);
/* The blocks that come were the apps area's: they are erased here. */
int disk_grow(const struct disk_resize *d);
/* fw89_storage_pack() for the volume mounted at MOUNT, before disk_shrink(). */
int storage_pack(const struct disk_resize *d, const char *mount);
/* After a cut of power: marks what still has a label in partitions that have a mark. Those blocks
 * are the apps area's, and a label left there would be taken for /data once the mark is gone. */
int disk_finish_release(const struct disk_resize *d);
