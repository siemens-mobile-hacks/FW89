/* SPDX-License-Identifier: MIT */
/*
 * lib/cardfat. "test_cardfat" checks the layouts and what a cut of power leaves; "test_cardfat CARD
 * PARTITION BLOCKS" formats a card image, and its partition as an image of its own for fsck.vfat
 * (run_cardfat_test.py).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cardfat/cardfat.h"

#define CHECK(cond) check((cond), #cond, __LINE__)

static int failures;
static uint32_t card_blocks;

static void check(int ok, const char *what, int line) {
	if (!ok && failures++ < 20)
		printf("  line %d, %u blocks: %s\n", line, card_blocks, what);
}

static void check_layout(uint32_t blocks) {
	struct cardfat f;
	card_blocks = blocks;
	CHECK(!cardfat_plan(&f, blocks, 1));
	CHECK(f.start >= 1 && f.data == f.start + f.reserved + 2 * f.fat + (f.bits == 32 ? 0 : 32));
	CHECK((uint64_t)f.data + (uint64_t)f.clusters * f.cluster <= blocks);
	CHECK(f.size == f.data - f.start + f.clusters * f.cluster);
	CHECK(blocks - (f.start + f.size) < f.cluster * 32u || f.bits != 32);
	CHECK((uint64_t)f.fat * 4096 >= ((uint64_t)f.clusters + 2) * f.bits);
	/* What a reader takes the type from. */
	CHECK((f.clusters < 4085 ? 12 : f.clusters < 65525 ? 16 : 32) == f.bits);
	CHECK(f.data % f.cluster == 0 && f.reserved < 65536);
	CHECK(f.data % (f.bits == 32 ? 8192 : blocks > 131072 ? 64 : 16) == 0);
	CHECK(f.bits != 32 || f.reserved >= 32);
}

struct image {
	int card, partition;
	uint32_t start;
	long left; /* writes until the power goes, or -1 */
};

static int image_write(void *ctx, uint32_t lba, const void *data, uint32_t count) {
	struct image *im = ctx;
	size_t n = (size_t)count * CARDFAT_SECTOR;
	if (im->left >= 0 && im->left-- == 0)
		return -EIO;
	if (im->partition >= 0 && lba >= im->start &&
	        pwrite(im->partition, data, n, (off_t)(lba - im->start) * CARDFAT_SECTOR) != (ssize_t)n)
		return -errno;
	return pwrite(im->card, data, n, (off_t)lba * CARDFAT_SECTOR) == (ssize_t)n ? 0 : -errno;
}

static unsigned last_percent;

static void progress(void *ctx, unsigned percent) {
	(void)ctx;
	CHECK(percent >= last_percent && percent <= 100);
	last_percent = percent;
}

static int format(struct image *im, uint32_t blocks) {
	static uint8_t buf[16 * CARDFAT_SECTOR];
	struct cardfat f;
	card_blocks = blocks;
	CHECK(!cardfat_plan(&f, blocks, 0x12345678));
	im->start = f.start;
	last_percent = 0;
	if (im->partition >= 0)
		CHECK(!ftruncate(im->partition, (off_t)f.size * CARDFAT_SECTOR));
	return cardfat_write(&f, &(struct cardfat_ops){im, image_write, progress}, buf, 16);
}

/* The first sector is the old one, nothing, or the finished one. */
static void check_cuts(void) {
	static uint8_t old[CARDFAT_SECTOR], now[CARDFAT_SECTOR], none[CARDFAT_SECTOR];
	char name[] = "cardfat-XXXXXX";
	struct image im = {.card = mkstemp(name), .partition = -1};
	CHECK(im.card >= 0);
	unlink(name);
	memset(old, 0x5A, sizeof(old));
	int done;
	long k = 0;
	do {
		CHECK(pwrite(im.card, old, sizeof(old), 0) == sizeof(old));
		im.left = k;
		done = !format(&im, 32768);
		CHECK(pread(im.card, now, sizeof(now), 0) == sizeof(now));
		CHECK(done ? now[510] == 0x55 && now[511] == 0xAA
		           : !memcmp(now, k ? none : old, sizeof(now)));
		k++;
	} while (!done);
	CHECK(k > 3 && last_percent == 100);
	close(im.card);
}

int main(int argc, char **argv) {
	struct cardfat f;
	if (argc == 4) {
		uint32_t blocks = (uint32_t)strtoul(argv[3], NULL, 0);
		struct image im = {.card = open(argv[1], O_RDWR | O_CREAT | O_TRUNC, 0644),
		        .partition = open(argv[2], O_RDWR | O_CREAT | O_TRUNC, 0644),
		        .left = -1};
		CHECK(im.card >= 0 && im.partition >= 0);
		CHECK(!ftruncate(im.card, (off_t)blocks * CARDFAT_SECTOR));
		CHECK(!format(&im, blocks));
		return failures ? 1 : 0;
	}
	CHECK(cardfat_plan(&f, 2047, 1) == -EINVAL);
	/* Every size near a change of the layout, and many between. */
	static const uint32_t edges[] = {
	        1, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 32768, 65536, 131072};
	for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
		for (uint32_t d = 0; d < 4000; d++) {
			check_layout(edges[i] * 2048 + d);
			if (edges[i] > 2)
				check_layout(edges[i] * 2048 - d);
		}
	for (uint32_t blocks = 2048; blocks < 0xFFF00000u; blocks += blocks / 1000 + 1)
		check_layout(blocks);
	check_cuts();
	return failures ? 1 : 0;
}
