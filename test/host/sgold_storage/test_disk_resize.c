/* SPDX-License-Identifier: MIT */
/*
 * fw89_disk_resize.c on a chip with the EL71's rule (doc/hw/nor-flash.md, fact 16): a 1 KiB region
 * with data in the second 16 bytes of any 32 is programmed once, from its first byte; one with data
 * in the first 16 only, any number of times.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <platform/disk_release.h>
#include <platform/flashmap.h>

#include "fw89_disk_resize.h"
#include "fw89_storage_progress.h"

#define BLOCK  0x20000u
#define BLOCKS 12u
#define PER    4u
#define HEADER (BLOCK - 32)

static uint8_t flash[BLOCKS * BLOCK], before[BLOCK];

uint32_t storage_progress_ms(void) {
	return 0;
}
void storage_progress_begin(unsigned total, unsigned block_kib) {
	(void)total, (void)block_kib;
}
void storage_progress_block(uint32_t started_ms, bool erased) {
	(void)started_ms, (void)erased;
}
void storage_progress_phase(enum fw89_storage_phase phase) {
	(void)phase;
}
int platform_volume_pack(const char *mount, uint32_t blocks, uint32_t *live) {
	(void)mount, (void)blocks, (void)live;
	return 0;
}

static int erase(struct mtd_dev_s *dev, off_t block, size_t n) {
	(void)dev;
	memset(flash + block * BLOCK, 0xff, n * BLOCK);
	return (int)n;
}

static ssize_t read_(struct mtd_dev_s *dev, off_t off, size_t n, uint8_t *buf) {
	(void)dev;
	memcpy(buf, flash + off, n);
	return (ssize_t)n;
}

static bool second_halves(const uint8_t *p, size_t from, size_t n) {
	for (size_t i = 0; i < n; i++)
		if ((from + i) & 16 && p[i] != 0xff)
			return true;
	return false;
}

static ssize_t bwrite(struct mtd_dev_s *dev, off_t unit, size_t n, const uint8_t *buf) {
	(void)dev;
	for (size_t off = unit * 16, end = off + n * 16, len; off < end; off += len, buf += len) {
		size_t in = off % 1024;
		uint8_t *region = flash + off - in;
		len = end - off < 1024 - in ? end - off : 1024 - in;
		bool blank = true;
		for (unsigned i = 0; i < 1024; i++)
			blank &= region[i] == 0xff;
		assert(!second_halves(region, 0, 1024));
		if (second_halves(buf, in, len))
			assert(blank && !in);
		for (size_t i = 0; i < len; i++) {
			assert(!(buf[i] & ~region[in + i]));
			region[in + i] = buf[i];
		}
	}
	return (ssize_t)n;
}

static void header(unsigned block) {
	static const uint8_t h[16] = {'F', 'F', 'S', '_', '0', 0, 0, 0, 5, 0, 0, 0, 0xf0, 0xff, 0xff, 0xff};
	memcpy(flash + block * BLOCK + HEADER, h, 16);
}

int main(void) {
	struct mtd_dev_s mtd = {.erase = erase, .bwrite = bwrite, .read = read_};
	struct disk_resize d = {.mtd = &mtd, .block = BLOCK, .header = HEADER, .count = BLOCKS, .n = PER, .per = PER};

	memset(flash, 0xff, sizeof(flash));
	for (unsigned i = 0; i < BLOCKS; i++)
		header(i);
	uint8_t *b = flash + BLOCK;
	memset(b, 0x11, 3 * 1024);
	memset(b + 256, 0xff, 64);         /* a hole in the middle, */
	memset(b + 1024, 0xff, 48);        /* one at the start of a region, */
	memset(b + 3 * 1024 - 80, 0xff, 80); /* and one at its end */
	for (unsigned i = 1; i < 40; i++)
		memset(b + HEADER - 32 * i, i, 16); /* records' table, in this and the region below */
	memcpy(before, b, BLOCK);

	assert(disk_shrink(&d) == 0);
	assert(!memcmp(flash + PER * BLOCK, before, HEADER) &&
	       !memcmp(flash + PER * BLOCK + HEADER, "FFS_0\0\0\0\6\0\0\0\xf0\xff\xff\xff", 16));
	for (unsigned i = 0; i < PER; i++)
		assert(disk_released(flash + i * BLOCK, HEADER));

	assert(disk_grow(&d) == 0);
	for (unsigned i = 0; i < PER; i++)
		assert(!disk_released(flash + i * BLOCK, HEADER) && !memcmp(flash + i * BLOCK + HEADER, "FFS_0", 6));
	assert(!memcmp(flash + PER * BLOCK, before, HEADER));
	puts("PASS");
	return 0;
}
