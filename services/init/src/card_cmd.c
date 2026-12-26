/* SPDX-License-Identifier: MIT */
/*
 * Debug commands for the memory card (test/emu/card_test.py):
 *
 *   fw89 card info        storaged's state and platform/sd's counters
 *   fw89 card sum PATH    CRC-32 (zlib's) of a file, read in 32 KiB pieces, with the time taken;
 *                         PATH may contain single spaces
 *   fw89 card raw N       reads N blocks from block 0 through platform/sd, with the time taken
 *   fw89 card tree DIR    every file under DIR (on /card or /data) with its size and CRC-32,
 *                         and every folder; DIR may hold single spaces (files_test.py)
 *   fw89 card format      a new file system for the card, as in Settings (storaged_format)
 *   fw89 card fault N     the next N transfer commands and CMD13s time out as if the card had
 *                         stopped answering (platform/sd's sd_inject_silence; video_test.py)
 *
 * Serial lines:
 *   card: info state <none|mounted|failed|usb|format> error <e> blocks <n> sdhc <0|1> mmc <0|1>
 *         clock <hz> gen <g> cd <high|low> probes <n> read <blocks> written <blocks> retries <n> errors <n>
 *         cd-events <n>
 *         (sdhc 1: block addressing, an SDHC card or an MMC card in sector mode)
 *   card: sum <size> <crc32, 8 hex digits> us <us> kib/s <k>
 *   card: raw <blocks> us <us> kib/s <k>
 *   card: tree <size> <crc32> <path under DIR>   card: tree dir <path under DIR>
 *   card: tree done <files>
 *   card: fault <n>      card: format <0 or -errno> ms <ms>
 *   card: FAIL <what> <errno>
 * Times are emulated (CLOCK_MONOTONIC).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <platform/sd.h>
#include <storaged/storaged.h>

#include "debug_cmd.h"

#define PIECE (32u * 1024u)

static uint8_t g_piece[PIECE] __attribute__((aligned(32)));
static uint32_t g_crc_table[256];

static uint64_t now_us(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
	if (!g_crc_table[1]) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			g_crc_table[i] = c;
		}
	}
	crc = ~crc;
	while (n--)
		crc = g_crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

static unsigned long kib_per_s(uint64_t bytes, uint64_t us) {
	return us ? (unsigned long)(bytes * 1000000u / 1024u / us) : 0;
}

static int fail(const char *what, int err) {
	printf("card: FAIL %s %d\n", what, err);
	return -1;
}

static int info(void) {
	static const char *const states[] = {"none", "mounted", "failed", "usb", "format"};
	struct storaged_card card;
	struct sd_stats st;

	storaged_get(&card);
	sd_get_stats(&st);
	printf("card: info state %s error %d blocks %lu sdhc %u mmc %u clock %lu gen %lu cd %s "
	       "probes %lu read %lu written %lu retries %lu errors %lu cd-events %lu\n",
	        card.state < 5 ? states[card.state] : "?", card.error, (unsigned long)card.blocks,
	        card.high_capacity, card.mmc, (unsigned long)card.clock_hz,
	        (unsigned long)card.generation, sd_cd_level() ? "high" : "low",
	        (unsigned long)st.probes, (unsigned long)st.blocks_read,
	        (unsigned long)st.blocks_written, (unsigned long)st.retries, (unsigned long)st.errors,
	        (unsigned long)st.cd_events);
	return 0;
}

static int sum(const char *path) {
	int fd = open(path, O_RDONLY);
	uint64_t size = 0;
	uint32_t crc = 0;
	ssize_t n;

	if (fd < 0)
		return fail("open", errno);
	uint64_t t0 = now_us();
	while ((n = read(fd, g_piece, PIECE)) > 0) {
		crc = crc32_update(crc, g_piece, (size_t)n);
		size += (uint64_t)n;
	}
	uint64_t us = now_us() - t0;
	int err = n < 0 ? errno : 0;
	close(fd);
	if (err)
		return fail("read", err);
	printf("card: sum %llu %08lX us %llu kib/s %lu\n", (unsigned long long)size, (unsigned long)crc,
	        (unsigned long long)us, kib_per_s(size, us));
	return 0;
}

static char g_tree[512];

static int crc_of(const char *path, uint64_t *size, uint32_t *crc) {
	int fd = open(path, O_RDONLY);
	ssize_t n;
	if (fd < 0)
		return errno;
	*size = 0;
	*crc = 0;
	while ((n = read(fd, g_piece, PIECE)) > 0) {
		*crc = crc32_update(*crc, g_piece, (size_t)n);
		*size += (uint64_t)n;
	}
	int err = n < 0 ? errno : 0;
	close(fd);
	return err;
}

/* g_tree holds the folder (len bytes); top is the length of DIR's part. */
static int tree_at(size_t len, size_t top, unsigned *files) {
	DIR *d = opendir(g_tree);
	struct dirent *e;
	int err = 0;
	if (!d)
		return fail("opendir", errno);
	while (!err && (e = readdir(d))) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		int w = snprintf(g_tree + len, sizeof(g_tree) - len, "/%s", e->d_name);
		if (w < 0 || (size_t)w >= sizeof(g_tree) - len) {
			err = fail("path", ENAMETOOLONG);
			break;
		}
		if (stat(g_tree, &st) != 0) {
			err = fail("stat", errno);
		} else if (S_ISDIR(st.st_mode)) {
			printf("card: tree dir %s\n", g_tree + top + 1);
			err = tree_at(len + (size_t)w, top, files);
		} else {
			uint64_t size = 0;
			uint32_t crc = 0;
			int r = crc_of(g_tree, &size, &crc);
			if (r)
				err = fail("read", r);
			else
				printf("card: tree %llu %08lX %s\n", (unsigned long long)size, (unsigned long)crc,
				        g_tree + top + 1);
			(*files)++;
		}
		g_tree[len] = '\0';
	}
	closedir(d);
	return err;
}

static int tree(const char *dir) {
	unsigned files = 0;
	size_t len = strlen(dir);
	if (len >= sizeof(g_tree))
		return fail("path", ENAMETOOLONG);
	memcpy(g_tree, dir, len + 1);
	if (tree_at(len, len, &files))
		return -1;
	printf("card: tree done %u\n", files);
	return 0;
}

static int raw(uint32_t blocks) {
	uint32_t per = PIECE / SD_BLOCK;

	uint64_t t0 = now_us();
	for (uint32_t lba = 0; lba < blocks; lba += per) {
		uint32_t n = blocks - lba < per ? blocks - lba : per;
		int ret = sd_read(lba, g_piece, n);
		if (ret < 0)
			return fail("raw", -ret);
	}
	uint64_t us = now_us() - t0;
	printf("card: raw %lu us %llu kib/s %lu\n", (unsigned long)blocks, (unsigned long long)us,
	        kib_per_s((uint64_t)blocks * SD_BLOCK, us));
	return 0;
}

int card_cmd(int argc, char *argv[]) {
	if (argc >= 2 && !strcmp(argv[1], "info"))
		return info();
	if (argc >= 3 && (!strcmp(argv[1], "sum") || !strcmp(argv[1], "tree"))) {
		char path[320];
		size_t len = 0;
		path[0] = 0;
		for (int i = 2; i < argc; i++) {
			int w = snprintf(path + len, sizeof(path) - len, "%s%s", i > 2 ? " " : "", argv[i]);
			if (w < 0 || (size_t)w >= sizeof(path) - len)
				return fail("path", ENAMETOOLONG);
			len += (size_t)w;
		}
		return argv[1][0] == 's' ? sum(path) : tree(path);
	}
	if (argc >= 2 && !strcmp(argv[1], "format")) {
		uint64_t start = now_us();
		struct storaged_format f = {.error = (int16_t)storaged_format()};
		for (f.busy = !f.error; f.busy; storaged_format_get(&f))
			usleep(20000);
		printf("card: format %d ms %lu\n", f.error, (unsigned long)((now_us() - start) / 1000));
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "fault")) {
		unsigned int n = (unsigned int)strtoul(argv[2], NULL, 0);
		sd_inject_silence(n);
		printf("card: fault %u\n", n);
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "raw"))
		return raw((uint32_t)strtoul(argv[2], NULL, 0));
	return fail("usage", EINVAL);
}
