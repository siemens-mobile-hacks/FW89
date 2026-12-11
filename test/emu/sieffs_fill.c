/* SPDX-License-Identifier: MIT */
/*
 * sieffs_fill: fills a phone's FFS volume in a copy of its fullflash until it is nearly full, as
 * a phone used for years is, for test/emu/ramboot_test.py (D68). Files of a few bytes to a few
 * KiB go under /fw89-fill, one in three is deleted again (its records stay as dead ones to
 * reclaim), until the volume holds RECORDS records; then 64 KiB files until FREE_KIB or less is
 * free. Pseudo-random with SEED, so a run is repeatable. Writes the image back.
 *
 *   sieffs_fill IMAGE OFFSET BLOCK_SIZE NBLOCKS ELKA|SGOLD2 NAME ID_LIMIT SCAN_FIRST RECORDS FREE_KIB SEED
 *
 * Prints "fill: <files> files, <records> records, <free> bytes free".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sieffs.h"

#define SLOTS 131072u
#define BLOCKS 2048u
#define MAX_FILES 60000u

static uint32_t keys[SLOTS], vals[SLOTS];
static sieffs_block_t blocks[BLOCKS];
static uint8_t scratch[16384], piece[8192], buf[65536];
static char live[MAX_FILES][32];
static sieffs_volume_t vol;
static uint8_t *image;
static uint32_t rng;

static int img_read(sieffs_flash_t *f, uint32_t off, void *out, uint32_t len) {
	memcpy(out, image + f->base + off, len);
	return 0;
}

static int img_program(sieffs_flash_t *f, uint32_t off, const void *in, uint32_t len) {
	const uint8_t *b = in;
	for (uint32_t i = 0; i < len; i++)
		image[f->base + off + i] &= b[i];
	return 0;
}

static int img_erase(sieffs_flash_t *f, uint32_t block) {
	memset(image + f->base + block * f->block_size, 0xFF, f->block_size);
	return 0;
}

static uint32_t rnd(uint32_t n) {
	rng = rng * 1103515245u + 12345u;
	return (rng >> 8) % n;
}

static uint32_t free_bytes(void) {
	uint32_t total, free;
	sieffs_statvfs(&vol, &total, &free);
	return free;
}

static int put(const char *path, uint32_t size) {
	sieffs_file_t f;
	int r = sieffs_open(&vol, path, SIEFFS_O_WRONLY | SIEFFS_O_CREAT | SIEFFS_O_TRUNC, piece, &f);
	if (r)
		return r;
	while (size && !r) {
		uint32_t n = size < sizeof(buf) ? size : (uint32_t)sizeof(buf);
		for (uint32_t i = 0; i < n; i++)
			buf[i] = (uint8_t)rnd(256);
		r = sieffs_write(&f, buf, n) == (int)n ? 0 : -1;
		size -= n;
	}
	int c = sieffs_close(&f);
	return r ? r : c;
}

int main(int argc, char **argv) {
	if (argc != 12) {
		fprintf(stderr, "usage: sieffs_fill IMAGE OFFSET BLOCK_SIZE NBLOCKS ELKA|SGOLD2 NAME ID_LIMIT "
		                "SCAN_FIRST RECORDS FREE_KIB SEED\n");
		return 2;
	}
	FILE *fp = fopen(argv[1], "r+b");
	long size;
	if (!fp || fseek(fp, 0, SEEK_END) || (size = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET))
		return perror(argv[1]), 1;
	image = malloc((size_t)size);
	if (!image || fread(image, 1, (size_t)size, fp) != (size_t)size)
		return perror(argv[1]), 1;

	sieffs_flash_t flash = {0};
	sieffs_config_t cfg = {0};
	flash.read = img_read;
	flash.program = img_program;
	flash.erase = img_erase;
	flash.base = (uint32_t)strtoul(argv[2], NULL, 0);
	flash.block_size = (uint32_t)strtoul(argv[3], NULL, 0);
	flash.nblocks = (uint32_t)strtoul(argv[4], NULL, 0);
	if (flash.nblocks > BLOCKS || (long)flash.base + (long)(flash.block_size * flash.nblocks) > size)
		return fprintf(stderr, "sieffs_fill: the volume is not in the image\n"), 1;
	cfg.layout = strcmp(argv[5], "ELKA") ? SIEFFS_LAYOUT_SGOLD2 : SIEFFS_LAYOUT_ELKA;
	cfg.name = argv[6];
	cfg.chunk_size = 2048;
	cfg.id_limit = (uint32_t)strtoul(argv[7], NULL, 0);
	cfg.scan_first = (uint32_t)strtoul(argv[8], NULL, 0);
	cfg.index.keys = keys;
	cfg.index.vals = vals;
	cfg.index.n = SLOTS;
	cfg.blocks = blocks;
	cfg.scratch = scratch;
	cfg.scratch_size = sizeof(scratch);
	int r = sieffs_mount(&vol, &flash, &cfg);
	if (r)
		return fprintf(stderr, "sieffs_fill: mount %d\n", r), 1;

	uint32_t records = (uint32_t)strtoul(argv[9], NULL, 0), keep = (uint32_t)strtoul(argv[10], NULL, 0) * 1024u;
	uint32_t nlive = 0, id = 0;
	char path[64];
	rng = (uint32_t)strtoul(argv[11], NULL, 0);
	sieffs_mkdir(&vol, "/fw89-fill");
	for (int d = 0; d < 64; d++) {
		snprintf(path, sizeof(path), "/fw89-fill/d%02d", d);
		sieffs_mkdir(&vol, path);
	}
	while (vol.nrecords < records && nlive < MAX_FILES) {
		uint32_t k = rnd(50);
		uint32_t len = k < 42 ? 20 + rnd(280) : k < 49 ? 300 + rnd(1700) : 2000 + rnd(18000);
		snprintf(live[nlive], sizeof(live[0]), "/fw89-fill/d%02u/f%05u", (unsigned)rnd(64), (unsigned)id++);
		if (put(live[nlive], len))
			break;
		nlive++;
		if (rnd(3) == 0) {
			uint32_t v = rnd(nlive);
			sieffs_unlink(&vol, live[v]);
			memcpy(live[v], live[--nlive], sizeof(live[0]));
		}
	}
	while (free_bytes() > keep) {
		uint32_t want = free_bytes() - keep;
		snprintf(path, sizeof(path), "/fw89-fill/big%05u", (unsigned)id++);
		if (put(path, want < sizeof(buf) ? want : (uint32_t)sizeof(buf)))
			break;
	}
	printf("fill: %u files, %u records, %u bytes free\n", (unsigned)nlive, (unsigned)vol.nrecords,
	       (unsigned)free_bytes());
	sieffs_unmount(&vol);
	if (fseek(fp, 0, SEEK_SET) || fwrite(image, 1, (size_t)size, fp) != (size_t)size || fclose(fp))
		return perror(argv[1]), 1;
	return 0;
}
