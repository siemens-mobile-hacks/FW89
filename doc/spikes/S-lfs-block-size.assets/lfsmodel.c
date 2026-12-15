/* SPDX-License-Identifier: MIT */
/*
 * History: /data was littlefs until D68 replaced it with sieffs; third_party/littlefs is gone, so
 * building this needs a littlefs checkout (v2.11.3) in its place.
 *
 * littlefs on /data's geometry, on a RAM block device, for doc/spikes/S-lfs-block-size.md.
 * Uses FW89's littlefs submodule (v2.11.3). Starts from the layout of a fresh FW89 /data
 * (/music/samples with the six samples, /cache/mediad/thumbs.pack, /settings) and then runs one
 * scenario:
 *
 *   fill DIRS MIN MAX   files of MIN..MAX bytes (pseudo-random) round-robin into DIRS new
 *                       directories until the file system is full; prints the blocks in use
 *                       after 50, 100, 200 files and at the end
 *   set FILES SIZE N    N updates of FILES settings files of SIZE bytes in /settings, in turn,
 *                       the way lib/safefile does it under NuttX: open <f>.tmp with O_TRUNC
 *                       and sync at once, write, close, remove <f>, rename <f>.tmp to <f>
 *                       (fs/littlefs/lfs_vfs.c, fs/vfs/fs_rename.c); prints block erases per
 *                       update, the most erases of one block, and bytes read per update
 *   dirs N              N empty directories; prints the blocks in use
 *
 *   cc -O2 -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -DLFS_NAME_MAX=32 -DLFS_ATTR_MAX=1022 \
 *      -I third_party/littlefs doc/spikes/S-lfs-block-size.assets/lfsmodel.c \
 *      third_party/littlefs/lfs.c third_party/littlefs/lfs_util.c -o tmp/lfsmodel
 *   tmp/lfsmodel BLOCK_SIZE BLOCK_COUNT PROG_SIZE CACHE_SIZE METADATA_MAX M18 SCENARIO ARGS...
 *
 * read_size is 16, lookahead 64 bytes, block_cycles 200 and inline_max littlefs's default, as
 * on /data. M18 1 replays the program-region rules of the EL71's M58PR512LE on every program and
 * counts the programs the chip would refuse (doc/spikes/S-lfs-block-size.md, "The EL71's program
 * regions"): a 1 KiB region with data in a 'B' half (bytes 16-31 of a 32-byte segment) is in
 * object mode and takes no further program until its block is erased, and its program must start
 * at the region's first byte; a region with 'A' half data only takes no 'B' half data later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lfs.h"

#define REGION 1024u

static uint8_t *g_img;
static uint8_t *g_mode; /* per 1 KiB region: 0 erased, 1 control, 2 object */
static uint32_t g_bs, g_bc;
static int g_m18;
static unsigned long long g_read, g_prog, g_erase, g_bad;
static unsigned long *g_erases;

static int bd_read(
        const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *buf, lfs_size_t n) {
	(void)c;
	memcpy(buf, g_img + (size_t)b * g_bs + o, n);
	g_read += n;
	return 0;
}

static void m18_check(size_t at, const uint8_t *p, size_t n) {
	while (n) {
		size_t region = at / REGION, room = REGION - at % REGION, len = n < room ? n : room;
		int bhalf = 0;
		for (size_t i = 0; i < len; i++)
			if (((at + i) & 0x10) && p[i] != 0xFF)
				bhalf = 1;
		if (g_mode[region] == 2 || (bhalf && g_mode[region] == 1) || (bhalf && at % REGION != 0))
			g_bad++;
		if (bhalf)
			g_mode[region] = 2;
		else if (!g_mode[region])
			g_mode[region] = 1;
		at += len;
		p += len;
		n -= len;
	}
}

static int bd_prog(
        const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *buf, lfs_size_t n) {
	(void)c;
	if (g_m18)
		m18_check((size_t)b * g_bs + o, buf, n);
	memcpy(g_img + (size_t)b * g_bs + o, buf, n);
	g_prog += n;
	return 0;
}

static int bd_erase(const struct lfs_config *c, lfs_block_t b) {
	(void)c;
	memset(g_img + (size_t)b * g_bs, 0xFF, g_bs);
	memset(g_mode + (size_t)b * (g_bs / REGION), 0, g_bs / REGION);
	g_erase++;
	g_erases[b]++;
	return 0;
}

static int bd_sync(const struct lfs_config *c) {
	(void)c;
	return 0;
}

static uint8_t g_data[1 << 16];
static uint32_t g_rng = 2463534242u;

static uint32_t rng(void) {
	g_rng ^= g_rng << 13;
	g_rng ^= g_rng >> 17;
	g_rng ^= g_rng << 5;
	return g_rng;
}

static int write_file(lfs_t *lfs, const char *path, size_t size) {
	lfs_file_t f;
	int err = lfs_file_open(lfs, &f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
	if (err)
		return err;
	while (size) {
		size_t n = size < sizeof(g_data) ? size : sizeof(g_data);
		for (size_t i = 0; i < n; i++)
			g_data[i] = (uint8_t)rng();
		lfs_ssize_t w = lfs_file_write(lfs, &f, g_data, n);
		if (w < 0) {
			lfs_file_close(lfs, &f);
			return (int)w;
		}
		size -= n;
	}
	return lfs_file_close(lfs, &f);
}

/* lib/safefile's update as NuttX runs it. */
static int nuttx_replace(lfs_t *lfs, const char *path, size_t size) {
	char tmp[64];
	lfs_file_t f;

	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	int err = lfs_file_open(lfs, &f, tmp, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
	if (err)
		return err;
	if ((err = lfs_file_sync(lfs, &f)))
		return err;
	for (size_t i = 0; i < size; i++)
		g_data[i] = (uint8_t)rng();
	if (lfs_file_write(lfs, &f, g_data, size) != (lfs_ssize_t)size)
		return -1;
	if ((err = lfs_file_close(lfs, &f)))
		return err;
	err = lfs_remove(lfs, path);
	if (err && err != LFS_ERR_NOENT)
		return err;
	return lfs_rename(lfs, tmp, path);
}

static long used(lfs_t *lfs) {
	return (long)lfs_fs_size(lfs);
}

int main(int argc, char *argv[]) {
	if (argc < 8) {
		fprintf(stderr, "usage: lfsmodel BLOCK_SIZE BLOCK_COUNT PROG_SIZE CACHE_SIZE METADATA_MAX "
		                "M18 fill DIRS MIN MAX | set FILES SIZE N | dirs N\n");
		return 2;
	}
	g_bs = (uint32_t)strtoul(argv[1], NULL, 0);
	g_bc = (uint32_t)strtoul(argv[2], NULL, 0);
	uint32_t prog = (uint32_t)strtoul(argv[3], NULL, 0);
	uint32_t cache = (uint32_t)strtoul(argv[4], NULL, 0);
	uint32_t mdmax = (uint32_t)strtoul(argv[5], NULL, 0);
	g_m18 = atoi(argv[6]);
	const char *sc = argv[7];

	g_img = malloc((size_t)g_bs * g_bc);
	g_mode = calloc((size_t)g_bs * g_bc / REGION, 1);
	g_erases = calloc(g_bc, sizeof(*g_erases));
	memset(g_img, 0xFF, (size_t)g_bs * g_bc);

	struct lfs_config cfg = {
	        .read = bd_read,
	        .prog = bd_prog,
	        .erase = bd_erase,
	        .sync = bd_sync,
	        .read_size = 16,
	        .prog_size = prog,
	        .block_size = g_bs,
	        .block_count = g_bc,
	        .block_cycles = 200,
	        .cache_size = cache,
	        .lookahead_size = 64,
	        .metadata_max = mdmax,
	};
	lfs_t lfs;
	if (lfs_format(&lfs, &cfg) || lfs_mount(&lfs, &cfg)) {
		fprintf(stderr, "format/mount failed\n");
		return 1;
	}

	static const size_t samples[] = {209669, 259649, 415279, 416154, 31493, 189089};
	char path[64];
	lfs_mkdir(&lfs, "/music");
	lfs_mkdir(&lfs, "/music/samples");
	for (unsigned i = 0; i < 6; i++) {
		snprintf(path, sizeof(path), "/music/samples/%u", i);
		write_file(&lfs, path, samples[i]);
	}
	lfs_mkdir(&lfs, "/cache");
	lfs_mkdir(&lfs, "/cache/mediad");
	write_file(&lfs, "/cache/mediad/thumbs.pack", 40800);
	lfs_mkdir(&lfs, "/settings");
	long base = used(&lfs);
	printf("config block %lu KiB x %lu prog %lu cache %lu metadata_max %lu inline_max %lu\n",
	        (unsigned long)(g_bs >> 10), (unsigned long)g_bc, (unsigned long)prog,
	        (unsigned long)cache, (unsigned long)mdmax, (unsigned long)lfs.inline_max);
	printf("fresh /data: %ld blocks\n", base);

	if (!strcmp(sc, "fill") && argc >= 11) {
		unsigned dirs = (unsigned)atoi(argv[8]);
		size_t lo = strtoul(argv[9], NULL, 0), hi = strtoul(argv[10], NULL, 0);
		unsigned long files = 0, bytes = 0;
		for (unsigned d = 0; d < dirs; d++) {
			snprintf(path, sizeof(path), "/t%u", d);
			lfs_mkdir(&lfs, path);
		}
		printf("after %u directories: %ld blocks\n", dirs, used(&lfs));
		for (;;) {
			size_t size = lo + (hi > lo ? rng() % (hi - lo + 1) : 0);
			snprintf(path, sizeof(path), "/t%lu/f%lu", files % dirs, files);
			if (write_file(&lfs, path, size))
				break;
			files++;
			bytes += size;
			if (files == 50 || files == 100 || files == 200)
				printf("after %lu files (%lu bytes): %ld blocks\n", files, bytes, used(&lfs));
		}
		printf("full after %lu files (%lu bytes): %ld blocks; %.1f KiB of flash per file\n", files,
		        bytes, used(&lfs),
		        (double)(used(&lfs) - base) * g_bs / 1024.0 / (double)(files ? files : 1));
	} else if (!strcmp(sc, "set") && argc >= 11) {
		unsigned nf = (unsigned)atoi(argv[8]);
		size_t size = strtoul(argv[9], NULL, 0);
		unsigned long n = strtoul(argv[10], NULL, 0);
		for (unsigned i = 0; i < nf; i++) {
			snprintf(path, sizeof(path), "/settings/ns%u", i);
			nuttx_replace(&lfs, path, size);
		}
		unsigned long long e0 = g_erase, r0 = g_read, p0 = g_prog, b0 = g_bad;
		for (unsigned long k = 0; k < n; k++) {
			snprintf(path, sizeof(path), "/settings/ns%lu", k % nf);
			if (nuttx_replace(&lfs, path, size)) {
				printf("update %lu failed\n", k);
				return 1;
			}
		}
		unsigned long most = 0;
		unsigned hot = 0;
		for (uint32_t b = 0; b < g_bc; b++) {
			if (g_erases[b] > most)
				most = g_erases[b];
			hot += g_erases[b] > 0;
		}
		printf("%lu updates: %.3f erases per update (%llu), %u blocks erased, most %lu; "
		       "read %.1f KB, programmed %.1f KB per update; %ld blocks in use\n",
		        n, (double)(g_erase - e0) / n, g_erase - e0, hot, most,
		        (double)(g_read - r0) / n / 1000, (double)(g_prog - p0) / n / 1000, used(&lfs));
		if (g_m18)
			printf("M18: %llu programs refused\n", g_bad - b0);
	} else if (!strcmp(sc, "dirs") && argc >= 9) {
		unsigned n = (unsigned)atoi(argv[8]);
		for (unsigned i = 0; i < n; i++) {
			snprintf(path, sizeof(path), "/d%u", i);
			lfs_mkdir(&lfs, path);
		}
		printf("after %u empty directories: %ld blocks\n", n, used(&lfs));
	} else {
		fprintf(stderr, "unknown scenario\n");
		return 2;
	}
	if (g_m18)
		printf("M18: %llu programs refused in all (including the fresh layout)\n", g_bad);
	lfs_unmount(&lfs);
	return 0;
}
