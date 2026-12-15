/* SPDX-License-Identifier: MIT */
/*
 * History: /data was littlefs until D68 replaced it with sieffs; third_party/littlefs is gone, so
 * building this needs a littlefs checkout (v2.11.3) in its place.
 *
 * littlefs cost per file rewrite on a RAM block device, for doc/hw/nor-flash.md ("metadata_max").
 * Uses FW89's littlefs submodule and /data's parameters (16-byte read and program, 1 KiB cache,
 * 64-byte lookahead, block_cycles 200) and rewrites 8 files round-robin, like "fw89 fs stress".
 *
 *   cc -O2 -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -DLFS_NAME_MAX=32 -DLFS_ATTR_MAX=1022 \
 *      -I third_party/littlefs doc/hw/nor-flash.assets/lfsbench.c third_party/littlefs/lfs.c \
 *      third_party/littlefs/lfs_util.c -o build/lfsbench
 *   build/lfsbench BLOCK_SIZE BLOCK_COUNT METADATA_MAX REWRITES MAX_FILE_SIZE MODE
 *
 * MODE nuttx: what NuttX does for "write a .tmp, rename it over the file": open the .tmp with
 * O_TRUNC and sync at once (fs/littlefs/lfs_vfs.c), write, close, remove the target
 * (fs/vfs/fs_rename.c), rename. MODE lfs: a plain in-place rewrite, committed at close.
 * Prints, per quarter of the run, the bytes read and programmed per rewrite (and the most read by
 * one rewrite) and the block erases.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lfs.h"

static uint8_t *g_img;
static uint32_t g_bs;
static unsigned long long g_read, g_prog, g_erase;

static int bd_read(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *buf, lfs_size_t n) {
	(void)c;
	memcpy(buf, g_img + (size_t)b * g_bs + o, n);
	g_read += n;
	return 0;
}

static int bd_prog(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *buf,
                   lfs_size_t n) {
	(void)c;
	memcpy(g_img + (size_t)b * g_bs + o, buf, n);
	g_prog += n;
	return 0;
}

static int bd_erase(const struct lfs_config *c, lfs_block_t b) {
	(void)c;
	memset(g_img + (size_t)b * g_bs, 0xFF, g_bs);
	g_erase++;
	return 0;
}

static int bd_sync(const struct lfs_config *c) {
	(void)c;
	return 0;
}

int main(int argc, char *argv[]) {
	if (argc != 7) {
		fprintf(stderr, "usage: lfsbench BLOCK_SIZE BLOCK_COUNT METADATA_MAX REWRITES "
		                "MAX_FILE_SIZE nuttx|lfs\n");
		return 2;
	}
	g_bs = strtoul(argv[1], NULL, 0);
	unsigned count = strtoul(argv[2], NULL, 0), mm = strtoul(argv[3], NULL, 0);
	unsigned rewrites = strtoul(argv[4], NULL, 0), max_size = strtoul(argv[5], NULL, 0);
	int nuttx = !strcmp(argv[6], "nuttx");
	static uint8_t data[4096];
	struct lfs_config cfg = {
	        .read = bd_read, .prog = bd_prog, .erase = bd_erase, .sync = bd_sync,
	        .read_size = 16, .prog_size = 16, .block_size = g_bs, .block_count = count,
	        .block_cycles = 200, .cache_size = 1024, .lookahead_size = 64, .metadata_max = mm,
	};
	lfs_t lfs;

	if (rewrites < 4 || max_size < 16 || max_size > sizeof(data))
		return 2;
	g_img = malloc((size_t)g_bs * count);
	memset(g_img, 0xFF, (size_t)g_bs * count);
	for (unsigned i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 7);
	if (lfs_format(&lfs, &cfg) || lfs_mount(&lfs, &cfg) || lfs_mkdir(&lfs, "stress"))
		return 1;

	unsigned long long r0 = g_read, p0 = g_prog, e0 = g_erase, most = 0;
	for (unsigned i = 0; i < rewrites; i++) {
		char path[32], tmp[40];
		unsigned size = 16 + (i * 7919u) % (max_size - 15);
		unsigned long long before = g_read;
		lfs_file_t f;
		snprintf(path, sizeof(path), "stress/f%02u", i % 8);
		snprintf(tmp, sizeof(tmp), "%s.tmp", path);
		if (nuttx) {
			lfs_file_open(&lfs, &f, tmp, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
			lfs_file_sync(&lfs, &f);
			lfs_file_write(&lfs, &f, data, size);
			lfs_file_close(&lfs, &f);
			lfs_remove(&lfs, path);
			if (lfs_rename(&lfs, tmp, path))
				return 1;
		} else {
			lfs_file_open(&lfs, &f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
			lfs_file_write(&lfs, &f, data, size);
			lfs_file_close(&lfs, &f);
		}
		if (g_read - before > most)
			most = g_read - before;
		if ((i + 1) % (rewrites / 4) == 0) {
			unsigned q = rewrites / 4;
			printf("after %5u: read %8llu B/rewrite (most %8llu), prog %5llu B/rewrite, "
			       "erases %llu\n",
			       i + 1, (g_read - r0) / q, most, (g_prog - p0) / q, g_erase - e0);
			r0 = g_read, p0 = g_prog, e0 = g_erase, most = 0;
		}
	}
	return 0;
}
