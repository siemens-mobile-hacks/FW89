/* SPDX-License-Identifier: MIT */
/*
 * The sieffs driver (third_party/sieffs) as FW89's /data uses it, on a synthetic volume in RAM
 * (formatted by sieffs itself; nothing from a phone):
 *
 * - leak: a new file whose write the flash refuses part-way, as a RAM boot's copies of the
 *   changed blocks run out (fw89_data.c, D68), gives back all its space at its close, without a
 *   remount. Before sieffs 17ef7ff its records stayed with no name until the next mount, which
 *   lost an owner's OBEX copy space (doc/ramboot.md).
 * - room: a new file of the free size statvfs gives (fs_statfs's f_bfree, f_bavail on flash
 *   images) fits, also on a nearly full volume.
 * - rename: what NuttX patch 0007 and lib/safefile rely on. A taken name is refused (EEXIST, or
 *   EISDIR / ENOTDIR) and both objects stay; a new case of the same name renames it; unlink then
 *   rename replaces.
 * - position: truncate and a refused flush keep the position (the glue leaves f_pos alone).
 * - grow: a volume whose region grew at the front with erased blocks (flash map 4, D114: the S75's
 *   and S68's second apps range went to /data) mounts with its files, and the mount formats the
 *   new blocks into it.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sieffs.h"

#define BLOCK   0x20000u
#define NBLOCKS 48u
#define SLOTS   65536u
#define PIECE   2048u

static uint8_t g_flash[BLOCK * NBLOCKS];
static uint8_t g_touched[NBLOCKS];
static uint32_t g_limit, g_ntouched;
static int g_layout = SIEFFS_LAYOUT_SGOLD2;
static uint32_t g_base; /* the flash's first block: a region that starts later (test_grow) */
static uint32_t g_keys[SLOTS], g_vals[SLOTS];
static sieffs_block_t g_blocks[NBLOCKS];
static uint8_t *g_scratch, *g_piece;
static uint8_t g_buf[4096];
static sieffs_volume_t g_vol;
static sieffs_flash_t g_fl;
static sieffs_config_t g_cfg;
static int g_failed;

#define CHECK(c)                                                                \
	do {                                                                        \
		if (!(c)) {                                                             \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			g_failed = 1;                                                       \
		}                                                                       \
	} while (0)

/* A block the flash has not changed since the limit was set is one more copy, as in a RAM boot. */
static int may_change(uint32_t block) {
	if (g_touched[block])
		return 1;
	if (g_ntouched >= g_limit)
		return 0;
	g_touched[block] = 1;
	g_ntouched++;
	return 1;
}

static void limit_changes(uint32_t limit) {
	memset(g_touched, 0, sizeof(g_touched));
	g_ntouched = 0;
	g_limit = limit;
}

static int fl_read(sieffs_flash_t *f, uint32_t off, void *buf, uint32_t len) {
	(void)f;
	memcpy(buf, g_flash + g_base * BLOCK + off, len);
	return 0;
}

static int fl_program(sieffs_flash_t *f, uint32_t off, const void *buf, uint32_t len) {
	(void)f;
	off += g_base * BLOCK;
	if (!may_change(off / BLOCK))
		return SIEFFS_ERR_IO;
	for (uint32_t i = 0; i < len; i++)
		g_flash[off + i] &= ((const uint8_t *)buf)[i];
	return 0;
}

static int fl_erase(sieffs_flash_t *f, uint32_t block) {
	(void)f;
	block += g_base;
	if (!may_change(block))
		return SIEFFS_ERR_IO;
	memset(g_flash + block * BLOCK, 0xFF, BLOCK);
	return 0;
}

static void mount(void) {
	memset(&g_vol, 0, sizeof(g_vol));
	memset(&g_cfg, 0, sizeof(g_cfg));
	g_cfg.layout = g_layout;
	g_cfg.name = "FFS_0";
	g_cfg.chunk_size = PIECE;
	g_cfg.index.keys = g_keys;
	g_cfg.index.vals = g_vals;
	g_cfg.index.n = SLOTS;
	g_cfg.blocks = g_blocks;
	g_cfg.scratch = g_scratch;
	g_cfg.scratch_size = (uint32_t)sieffs_scratch_size();
	int r = sieffs_mount(&g_vol, &g_fl, &g_cfg);
	if (r) {
		fprintf(stderr, "mount: %d\n", r);
		exit(1);
	}
}

static void remount(void) {
	CHECK(sieffs_unmount(&g_vol) == 0);
	mount();
}

static uint32_t free_bytes(void) {
	uint32_t total, freeb;
	sieffs_statvfs(&g_vol, &total, &freeb);
	return freeb;
}

/* Writes a new file of size bytes seeded by seed; returns the first failed call's result. */
static int put(const char *path, uint32_t size, uint32_t seed) {
	sieffs_file_t f;
	int r = sieffs_open(&g_vol, path, SIEFFS_O_WRONLY | SIEFFS_O_CREAT | SIEFFS_O_TRUNC, g_piece, &f);
	if (r)
		return r;
	for (uint32_t done = 0; done < size && r == 0;) {
		uint32_t n = size - done < sizeof(g_buf) ? size - done : (uint32_t)sizeof(g_buf);
		for (uint32_t i = 0; i < n; i++)
			g_buf[i] = (uint8_t)((done + i) * 31u + seed);
		int w = sieffs_write(&f, g_buf, n);
		if (w != (int)n)
			r = w < 0 ? w : SIEFFS_ERR_IO;
		done += n;
	}
	int c = sieffs_close(&f);
	return r ? r : c;
}

static int same(const char *path, uint32_t size, uint32_t seed) {
	sieffs_file_t f;
	sieffs_stat_t st;
	if (sieffs_stat(&g_vol, path, &st) || st.size != size ||
	    sieffs_open(&g_vol, path, SIEFFS_O_RDONLY, NULL, &f))
		return 0;
	int ok = 1;
	for (uint32_t done = 0; done < size && ok;) {
		uint32_t n = size - done < sizeof(g_buf) ? size - done : (uint32_t)sizeof(g_buf);
		ok = sieffs_read(&f, g_buf, n) == (int)n;
		for (uint32_t i = 0; i < n && ok; i++)
			ok = g_buf[i] == (uint8_t)((done + i) * 31u + seed);
		done += n;
	}
	sieffs_close(&f);
	return ok;
}

/* A fresh volume with a used, scattered look: files of many sizes, every third one removed. */
static void make_volume(uint32_t files) {
	char path[64];
	memset(g_flash, 0xFF, sizeof(g_flash));
	limit_changes(NBLOCKS);
	mount();
	CHECK(sieffs_format(&g_vol) == 0);
	CHECK(sieffs_mkdir(&g_vol, "/Misc") == 0);
	for (uint32_t i = 0; i < files; i++) {
		snprintf(path, sizeof(path), "/Misc/f%03u.bin", (unsigned)i);
		CHECK(put(path, 1000 + (i * 7919u) % 60000u, i) == 0);
	}
	for (uint32_t i = 0; i < files; i += 3) {
		snprintf(path, sizeof(path), "/Misc/f%03u.bin", (unsigned)i);
		CHECK(sieffs_unlink(&g_vol, path) == 0);
	}
	remount();
}

static void test_leak(void) {
	static const uint32_t limits[] = {2, 4, 8, 16};
	for (size_t k = 0; k < sizeof(limits) / sizeof(limits[0]); k++) {
		sieffs_stat_t st;
		make_volume(120);
		uint32_t before = free_bytes(), records = g_vol.nrecords;
		limit_changes(limits[k]);
		int r = put("/big.mp3", 3000000, 1);
		uint32_t after = free_bytes();
		printf("leak: at most %u blocks change: write %d, free %u -> %u, records %u -> %u\n",
		       (unsigned)limits[k], r, (unsigned)before, (unsigned)after, (unsigned)records,
		       (unsigned)g_vol.nrecords);
		CHECK(r != 0);
		CHECK(sieffs_stat(&g_vol, "/big.mp3", &st) == SIEFFS_ERR_NOENT);
		CHECK(after == before);
		CHECK(g_vol.nrecords == records);
		limit_changes(NBLOCKS);
		remount();
		CHECK(free_bytes() == before);
		CHECK(same("/Misc/f001.bin", 1000 + 7919u, 1));
	}
}

static void test_room(void) {
	static const uint32_t fills[] = {0, 120, 160};
	for (size_t k = 0; k < sizeof(fills) / sizeof(fills[0]); k++) {
		make_volume(fills[k]);
		uint32_t room = free_bytes();
		int r = put("/room.bin", room, 2);
		printf("room: %u files, %u bytes free, a file of that size: %d\n", (unsigned)fills[k],
		       (unsigned)room, r);
		CHECK(room > 0);
		CHECK(r == 0);
		CHECK(same("/room.bin", room, 2));
		remount();
		CHECK(same("/room.bin", room, 2));
	}
}

static void test_rename(void) {
	sieffs_stat_t st;
	make_volume(0);
	CHECK(put("/a.txt", 5000, 3) == 0);
	CHECK(put("/b.txt", 7000, 4) == 0);
	CHECK(sieffs_mkdir(&g_vol, "/d") == 0);
	CHECK(sieffs_mkdir(&g_vol, "/e") == 0);

	CHECK(sieffs_rename(&g_vol, "/a.txt", "/b.txt") == SIEFFS_ERR_EXIST);
	CHECK(sieffs_rename(&g_vol, "/a.txt", "/B.TXT") == SIEFFS_ERR_EXIST);
	CHECK(sieffs_rename(&g_vol, "/a.txt", "/d") == SIEFFS_ERR_ISDIR);
	CHECK(sieffs_rename(&g_vol, "/d", "/a.txt") == SIEFFS_ERR_NOTDIR);
	CHECK(sieffs_rename(&g_vol, "/d", "/e") == SIEFFS_ERR_EXIST);
	CHECK(same("/a.txt", 5000, 3));
	CHECK(same("/b.txt", 7000, 4));
	CHECK(sieffs_stat(&g_vol, "/d", &st) == 0 && (st.attributes & SIEFFS_ATTR_DIR));
	CHECK(sieffs_stat(&g_vol, "/e", &st) == 0 && (st.attributes & SIEFFS_ATTR_DIR));

	CHECK(sieffs_rename(&g_vol, "/a.txt", "/A.TXT") == 0);
	CHECK(sieffs_stat(&g_vol, "/a.txt", &st) == 0 && !strcmp(st.name, "A.TXT"));
	CHECK(same("/A.TXT", 5000, 3));
	CHECK(sieffs_rename(&g_vol, "/d", "/D") == 0);
	CHECK(sieffs_stat(&g_vol, "/d", &st) == 0 && !strcmp(st.name, "D"));

	/* lib/safefile's replace: unlink, then rename. */
	CHECK(sieffs_unlink(&g_vol, "/b.txt") == 0);
	CHECK(sieffs_rename(&g_vol, "/A.TXT", "/b.txt") == 0);
	CHECK(same("/b.txt", 5000, 3));
	CHECK(sieffs_stat(&g_vol, "/A.TXT", &st) == SIEFFS_ERR_NOENT);
	remount();
	CHECK(same("/b.txt", 5000, 3));
	CHECK(sieffs_stat(&g_vol, "/D", &st) == 0 && !strcmp(st.name, "D"));
}

static void test_position(void) {
	sieffs_file_t f;
	make_volume(0);
	CHECK(put("/p.bin", 10000, 5) == 0);
	CHECK(sieffs_open(&g_vol, "/p.bin", SIEFFS_O_RDWR, g_piece, &f) == 0);
	CHECK(sieffs_seek(&f, 6000, SIEFFS_SEEK_SET) == 6000);
	CHECK(sieffs_truncate(&f, 3000) == 0);
	CHECK(f.pos == 6000 && f.size == 3000);
	CHECK(sieffs_truncate(&f, 8000) == 0);
	CHECK(f.pos == 6000 && f.size == 8000);

	CHECK(sieffs_write(&f, "xyz", 3) == 3);
	uint32_t pos = f.pos;
	limit_changes(0);
	CHECK(sieffs_flush(&f) != 0);
	CHECK(f.pos == pos);
	limit_changes(NBLOCKS);
	CHECK(sieffs_close(&f) == 0);
}

static void test_grow(void) {
	const uint32_t head = 16;
	char path[64];
	memset(g_flash, 0xFF, sizeof(g_flash));
	limit_changes(NBLOCKS);
	g_base = head;
	g_fl.nblocks = NBLOCKS - head;
	mount();
	CHECK(sieffs_format(&g_vol) == 0);
	CHECK(sieffs_mkdir(&g_vol, "/Misc") == 0);
	for (uint32_t i = 0; i < 40; i++) {
		snprintf(path, sizeof(path), "/Misc/f%03u.bin", (unsigned)i);
		CHECK(put(path, 1000 + (i * 7919u) % 60000u, i) == 0);
	}
	uint32_t before = free_bytes();
	CHECK(sieffs_unmount(&g_vol) == 0);
	g_base = 0;
	g_fl.nblocks = NBLOCKS;
	mount();
	uint32_t after = free_bytes();
	printf("grow: %u blocks in front, free %u -> %u bytes\n", (unsigned)head, (unsigned)before,
	       (unsigned)after);
	CHECK(after >= before + (head - 1) * (BLOCK - 32));
	for (uint32_t i = 0; i < 40; i++) {
		snprintf(path, sizeof(path), "/Misc/f%03u.bin", (unsigned)i);
		CHECK(same(path, 1000 + (i * 7919u) % 60000u, i));
	}
	CHECK(put("/big.bin", before + BLOCK, 7) == 0);
	remount();
	CHECK(same("/big.bin", before + BLOCK, 7));
	CHECK(same("/Misc/f039.bin", 1000 + (39 * 7919u) % 60000u, 39));
}

int main(void) {
	g_scratch = malloc(sieffs_scratch_size());
	g_piece = malloc(sieffs_piece_size(PIECE));
	if (!g_scratch || !g_piece)
		return 1;
	g_fl.read = fl_read;
	g_fl.program = fl_program;
	g_fl.erase = fl_erase;
	g_fl.block_size = BLOCK;
	g_fl.nblocks = NBLOCKS;
	test_leak();
	test_room();
	test_rename();
	test_position();
	test_grow();
	g_layout = SIEFFS_LAYOUT_ELKA;
	test_grow();
	g_layout = SIEFFS_LAYOUT_SGOLD2;
	free(g_scratch);
	free(g_piece);
	puts(g_failed ? "FAIL" : "PASS");
	return g_failed;
}
