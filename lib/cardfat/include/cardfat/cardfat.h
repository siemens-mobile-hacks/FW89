/* SPDX-License-Identifier: MIT */
/*
 * A new file system for a memory card: one partition with FAT12, FAT16 or FAT32, laid out as the SD
 * Association's file system specification lays out a card of its size. Cluster 2 starts on a
 * boundary the card's flash likes, so a cluster is never spread over two of its blocks.
 */
#pragma once

#include <stdint.h>

#define CARDFAT_SECTOR 512u

struct cardfat {
	uint32_t blocks;   /* of the card, 512 bytes each */
	uint32_t start;    /* the partition's first */
	uint32_t size;     /* of the partition */
	uint32_t reserved; /* before the first FAT, with the partition's boot sector */
	uint32_t fat;      /* sectors of one of the two FATs */
	uint32_t data;     /* the card's sector where cluster 2 starts */
	uint32_t clusters;
	uint32_t serial;
	uint8_t cluster; /* sectors */
	uint8_t bits;    /* 12, 16 or 32 */
};

/* The layout for a card of BLOCKS sectors. 0, or -EINVAL for one under 1 MiB. */
int cardfat_plan(struct cardfat *f, uint32_t blocks, uint32_t serial);

struct cardfat_ops {
	void *ctx;
	/* Writes COUNT sectors at LBA. 0 or a negative errno, which ends the format. */
	int (*write)(void *ctx, uint32_t lba, const void *data, uint32_t count);
	/* Optional: how much is done, 0 to 100. */
	void (*progress)(void *ctx, unsigned percent);
};

/*
 * Writes it. BUF has SECTORS sectors. The partition table goes first and comes back last: after a
 * cut in between the card has no file system, and never half of one. 0 or the first error.
 */
int cardfat_write(
        const struct cardfat *f, const struct cardfat_ops *ops, void *buf, uint32_t sectors);
