/* SPDX-License-Identifier: MIT */
/* A memory card's new file system (cardfat/cardfat.h). */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "cardfat/cardfat.h"

#define ROOT_SECTORS 32u /* FAT12, FAT16: 512 entries */
#define MAX_FAT12    4084u
#define MAX_FAT16    65524u
#define INFO_SECTOR  1u
#define COPY_SECTOR  6u /* FAT32: the boot sector and the info sector once more */

/* The specification's sizes: sectors of a cluster and of the boundary, up to this many MiB. */
static const struct {
	uint32_t mib;
	uint8_t cluster, bits;
	uint16_t boundary;
} sizes[] = {
        {8, 16, 12, 16},
        {64, 32, 12, 32},
        {256, 32, 16, 64},
        {1024, 32, 16, 128},
        {2048, 64, 16, 128},
        {4096, 32, 32, 8192}, /* between the specification's: enough clusters for FAT32 */
        {65536, 64, 32, 8192},
        {UINT32_MAX, 128, 32, 32768},
};

static uint32_t round_up(uint32_t n, uint32_t unit) {
	return (n + unit - 1) / unit * unit;
}

int cardfat_plan(struct cardfat *f, uint32_t blocks, uint32_t serial) {
	unsigned i = 0;
	if (blocks < 2048)
		return -EINVAL;
	while (blocks > (uint64_t)sizes[i].mib * 2048)
		i++;
	*f = (struct cardfat){
	        .blocks = blocks, .serial = serial, .cluster = sizes[i].cluster, .bits = sizes[i].bits};
	uint32_t boundary = sizes[i].boundary;
	/* A few clusters more than there will be: the area before them isn't taken off yet. */
	uint32_t most = blocks / f->cluster + 2;
	f->fat = (uint32_t)(((uint64_t)most * f->bits + CARDFAT_SECTOR * 8 - 1) / (CARDFAT_SECTOR * 8));
	if (f->bits == 32) {
		f->start = boundary;
		f->data = round_up(f->start + 32 + 2 * f->fat, boundary);
		f->reserved = f->data - 2 * f->fat - f->start;
	} else {
		uint32_t before = 1 + 2 * f->fat + ROOT_SECTORS;
		f->data = round_up(1 + before, boundary);
		f->start = f->data - before;
		f->reserved = 1;
	}
	f->clusters = (blocks - f->data) / f->cluster;
	if (f->bits == 12 && f->clusters > MAX_FAT12)
		f->clusters = MAX_FAT12;
	if (f->bits == 16 && f->clusters > MAX_FAT16)
		f->clusters = MAX_FAT16;
	f->size = f->data - f->start + f->clusters * f->cluster;
	return 0;
}

static void put16(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
	put16(p, v);
	put16(p + 2, v >> 16);
}

/* A partition table's cylinder, head and sector, for 255 heads and 63 sectors. */
static void put_chs(uint8_t *p, uint32_t lba) {
	uint32_t c = lba / (255 * 63), h = lba / 63 % 255, s = lba % 63 + 1;
	if (c > 1023)
		c = 1023, h = 254, s = 63;
	p[0] = (uint8_t)h;
	p[1] = (uint8_t)(s | (c >> 8) << 6);
	p[2] = (uint8_t)c;
}

static void partition_table(const struct cardfat *f, uint8_t *s) {
	uint8_t *p = s + 446;
	bool lba = f->start + f->size > 1024u * 255 * 63;
	put_chs(p + 1, f->start);
	p[4] = f->bits == 12     ? 0x01
	       : f->bits == 32   ? (lba ? 0x0C : 0x0B)
	       : f->size < 65536 ? 0x04
	                         : 0x06;
	put_chs(p + 5, f->start + f->size - 1);
	put32(p + 8, f->start);
	put32(p + 12, f->size);
	put16(s + 510, 0xAA55);
}

static void boot_sector(const struct cardfat *f, uint8_t *s) {
	memcpy(s,
	        "\xEB\x00\x90"
	        "FW89    ",
	        11);
	put16(s + 11, CARDFAT_SECTOR);
	s[13] = f->cluster;
	put16(s + 14, f->reserved);
	s[16] = 2;
	bool big = f->bits == 32 || f->size > 0xFFFF;
	put16(s + 19, big ? 0 : f->size);
	s[21] = 0xF8;
	put16(s + 24, 63);
	put16(s + 26, 255);
	put32(s + 28, f->start);
	put32(s + 32, big ? f->size : 0);
	uint8_t *e = s + 36;
	if (f->bits == 32) {
		s[1] = 0x58;
		put32(s + 36, f->fat);
		put32(s + 44, 2);
		put16(s + 48, INFO_SECTOR);
		put16(s + 50, COPY_SECTOR);
		e = s + 64;
	} else {
		s[1] = 0x3C;
		put16(s + 17, ROOT_SECTORS * 16);
		put16(s + 22, f->fat);
	}
	e[0] = 0x80;
	e[2] = 0x29;
	put32(e + 3, f->serial);
	memcpy(e + 7, "NO NAME    ", 11);
	memcpy(e + 18, f->bits == 12 ? "FAT12   " : f->bits == 16 ? "FAT16   " : "FAT32   ", 8);
	put16(s + 510, 0xAA55);
}

/* What sector LBA behind the partition table gets. */
static void sector(const struct cardfat *f, uint32_t lba, uint8_t *s) {
	uint32_t at = lba - f->start;
	memset(s, 0, CARDFAT_SECTOR);
	if (at < f->reserved) {
		bool copy = f->bits == 32 && at >= COPY_SECTOR;
		at -= copy ? COPY_SECTOR : 0;
		if (at == 0) {
			boot_sector(f, s);
		} else if (f->bits == 32 && at <= 2) {
			if (at == INFO_SECTOR) {
				put32(s, 0x41615252);
				put32(s + 484, 0x61417272);
				put32(s + 488, f->clusters - 1); /* cluster 2 is the root */
				put32(s + 492, 3);
			}
			put16(s + 510, 0xAA55);
		}
		return;
	}
	at -= f->reserved;
	if (at != 0 && at != f->fat)
		return;
	if (f->bits == 32) {
		put32(s, 0x0FFFFFF8);
		put32(s + 4, 0x0FFFFFFF);
		put32(s + 8, 0x0FFFFFFF);
	} else {
		put32(s, f->bits == 16 ? 0xFFFFFFF8 : 0x00FFFFF8);
	}
}

int cardfat_write(
        const struct cardfat *f, const struct cardfat_ops *ops, void *buf, uint32_t sectors) {
	uint8_t *b = buf;
	uint32_t end = f->data + (f->bits == 32 ? f->cluster : 0);
	memset(b, 0, CARDFAT_SECTOR);
	int ret = ops->write(ops->ctx, 0, b, 1);
	for (uint32_t lba = f->start; lba < end && !ret;) {
		uint32_t n = end - lba < sectors ? end - lba : sectors;
		for (uint32_t i = 0; i < n; i++)
			sector(f, lba + i, b + i * CARDFAT_SECTOR);
		ret = ops->write(ops->ctx, lba, b, n);
		lba += n;
		if (ops->progress)
			ops->progress(
			        ops->ctx, (unsigned)((uint64_t)(lba - f->start) * 100 / (end - f->start)));
	}
	if (ret)
		return ret;
	memset(b, 0, CARDFAT_SECTOR);
	partition_table(f, b);
	return ops->write(ops->ctx, 0, b, 1);
}
