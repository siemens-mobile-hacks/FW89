/* SPDX-License-Identifier: MIT */
/*
 * mklfs: builds a littlefs image of FW89's /data region on the host, optionally holding the
 * files of a directory, or lists the files in one.
 *
 *   mklfs --block-size B --block-count N --out IMG [--dir DIR]
 *   mklfs --block-size B --block-count N --ls IMG
 *   mklfs --config
 *
 * The littlefs parameters are those NuttX mounts /data with (os/nuttx/boards/pmb887x/src/
 * fw89_data.c and configs/common/data.defconfig, metadata_max through FW89's NuttX patch
 * os/nuttx/patches/0001-littlefs-metadata-max.patch); --config prints them, and the host test
 * test/host/mklfs compares them with those files. B and N are the board's data block size and
 * count (gen/flashmap.json); tools/fw89.py passes them. The image is cut after its last block
 * that isn't erased: fw89img build-flash --data-image erases the rest of the region.
 *
 * --ls prints "<path> <size> <fnv1a-32 of the contents>" per file and "<path>/" per directory.
 */
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "lfs.h"

#define PROG_SIZE    16
#define CACHE_SIZE   1024
#define LOOKAHEAD    64
#define BLOCK_CYCLES 200
#define METADATA_MAX 16384

static uint8_t *g_img;
static uint32_t g_block_size;

static int bd_read(
        const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buf, lfs_size_t size) {
	(void)c;
	memcpy(buf, g_img + (size_t)block * g_block_size + off, size);
	return 0;
}

/* NOR: programming only clears bits. littlefs never programs a byte twice between erases. */
static int bd_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buf,
        lfs_size_t size) {
	(void)c;
	uint8_t *p = g_img + (size_t)block * g_block_size + off;
	const uint8_t *s = buf;

	for (lfs_size_t i = 0; i < size; i++) {
		if (p[i] != 0xFF) {
			fprintf(stderr, "mklfs: program over programmed byte in block %u at %u\n",
			        (unsigned)block, (unsigned)(off + i));
			return LFS_ERR_IO;
		}
		p[i] = s[i];
	}
	return 0;
}

static int bd_erase(const struct lfs_config *c, lfs_block_t block) {
	(void)c;
	memset(g_img + (size_t)block * g_block_size, 0xFF, g_block_size);
	return 0;
}

static int bd_sync(const struct lfs_config *c) {
	(void)c;
	return 0;
}

static struct lfs_config config(uint32_t block_size, uint32_t block_count) {
	struct lfs_config cfg = {
	        .read = bd_read,
	        .prog = bd_prog,
	        .erase = bd_erase,
	        .sync = bd_sync,
	        .read_size = PROG_SIZE,
	        .prog_size = PROG_SIZE,
	        .block_size = block_size,
	        .block_count = block_count,
	        .block_cycles = BLOCK_CYCLES,
	        .cache_size = CACHE_SIZE,
	        .lookahead_size = LOOKAHEAD,
	        .metadata_max = METADATA_MAX,
	        .name_max = LFS_NAME_MAX,
	        .file_max = LFS_FILE_MAX,
	        .attr_max = LFS_ATTR_MAX,
	};
	return cfg;
}

static int die(const char *what, const char *path, int err) {
	fprintf(stderr, "mklfs: %s %s: %d\n", what, path, err);
	return 1;
}

static int copy_file(lfs_t *lfs, const char *src, const char *dst) {
	FILE *f = fopen(src, "rb");
	lfs_file_t file;
	char buf[4096];
	size_t n;
	int err;

	if (!f)
		return die("open", src, errno);
	if ((err = lfs_file_open(lfs, &file, dst, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL)) < 0) {
		fclose(f);
		return die("create", dst, err);
	}
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		if ((err = lfs_file_write(lfs, &file, buf, (lfs_size_t)n)) != (int)n) {
			fclose(f);
			lfs_file_close(lfs, &file);
			return die("write", dst, err);
		}
	}
	fclose(f);
	if ((err = lfs_file_close(lfs, &file)) < 0)
		return die("close", dst, err);
	return 0;
}

static int cmp_names(const void *a, const void *b) {
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Copies the directory src into dst ("" is the root), in name order so images are repeatable. */
static int copy_dir(lfs_t *lfs, const char *src, const char *dst) {
	DIR *d = opendir(src);
	struct dirent *e;
	char **names = NULL;
	size_t count = 0;
	int ret = 0;

	if (!d)
		return die("open", src, errno);
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		names = realloc(names, (count + 1) * sizeof(*names));
		names[count++] = strdup(e->d_name);
	}
	closedir(d);
	if (count)
		qsort(names, count, sizeof(*names), cmp_names);

	for (size_t i = 0; i < count && !ret; i++) {
		char s[4096], t[LFS_NAME_MAX * 8];
		struct stat st;
		if (strlen(names[i]) > LFS_NAME_MAX) {
			fprintf(stderr, "mklfs: %s/%s: name longer than %d bytes\n", src, names[i],
			        LFS_NAME_MAX);
			ret = 1;
			break;
		}
		snprintf(s, sizeof(s), "%s/%s", src, names[i]);
		if ((size_t)snprintf(t, sizeof(t), "%s/%s", dst, names[i]) >= sizeof(t)) {
			ret = die("path too long", s, ENAMETOOLONG);
			break;
		}
		if (lstat(s, &st) < 0) {
			ret = die("stat", s, errno);
		} else if (S_ISDIR(st.st_mode)) {
			int err = lfs_mkdir(lfs, t);
			ret = err < 0 ? die("mkdir", t, err) : copy_dir(lfs, s, t);
		} else if (S_ISREG(st.st_mode)) {
			ret = copy_file(lfs, s, t);
		} else {
			fprintf(stderr, "mklfs: %s: not a file or directory\n", s);
			ret = 1;
		}
	}
	for (size_t i = 0; i < count; i++)
		free(names[i]);
	free(names);
	return ret;
}

static int list_dir(lfs_t *lfs, const char *path) {
	lfs_dir_t dir;
	struct lfs_info info;
	int err;

	if ((err = lfs_dir_open(lfs, &dir, path[0] ? path : "/")) < 0)
		return die("open", path, err);
	while ((err = lfs_dir_read(lfs, &dir, &info)) > 0) {
		char p[1024];
		if (!strcmp(info.name, ".") || !strcmp(info.name, ".."))
			continue;
		snprintf(p, sizeof(p), "%s/%s", path, info.name);
		if (info.type == LFS_TYPE_DIR) {
			printf("%s/\n", p);
			if (list_dir(lfs, p))
				return 1;
			continue;
		}
		lfs_file_t file;
		uint8_t buf[4096];
		uint32_t h = 2166136261u;
		lfs_ssize_t n;
		if ((err = lfs_file_open(lfs, &file, p, LFS_O_RDONLY)) < 0)
			return die("open", p, err);
		while ((n = lfs_file_read(lfs, &file, buf, sizeof(buf))) > 0)
			for (lfs_ssize_t i = 0; i < n; i++)
				h = (h ^ buf[i]) * 16777619u;
		lfs_file_close(lfs, &file);
		if (n < 0)
			return die("read", p, (int)n);
		printf("%s %lu %08x\n", p, (unsigned long)info.size, (unsigned)h);
	}
	lfs_dir_close(lfs, &dir);
	return err < 0 ? die("read", path, err) : 0;
}

static int usage(void) {
	fprintf(stderr, "usage: mklfs --block-size B --block-count N --out IMG [--dir DIR]\n"
	                "       mklfs --block-size B --block-count N --ls IMG\n"
	                "       mklfs --config\n");
	return 2;
}

int main(int argc, char *argv[]) {
	const char *out = NULL, *dir = NULL, *ls = NULL;
	unsigned long block_size = 0, block_count = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--config")) {
			printf("read_size %d prog_size %d cache_size %d lookahead_size %d block_cycles %d "
			       "metadata_max %d name_max %d file_max %ld attr_max %d\n",
			        PROG_SIZE, PROG_SIZE, CACHE_SIZE, LOOKAHEAD, BLOCK_CYCLES, METADATA_MAX,
			        LFS_NAME_MAX, (long)LFS_FILE_MAX, LFS_ATTR_MAX);
			return 0;
		}
		if (!v)
			return usage();
		if (!strcmp(a, "--block-size"))
			block_size = strtoul(v, NULL, 0);
		else if (!strcmp(a, "--block-count"))
			block_count = strtoul(v, NULL, 0);
		else if (!strcmp(a, "--out"))
			out = v;
		else if (!strcmp(a, "--dir"))
			dir = v;
		else if (!strcmp(a, "--ls"))
			ls = v;
		else
			return usage();
		i++;
	}
	if (!block_size || block_size % CACHE_SIZE || block_count < 2 || !(out || ls) || (out && ls))
		return usage();

	size_t size = (size_t)block_size * block_count;
	g_block_size = (uint32_t)block_size;
	g_img = malloc(size);
	if (!g_img)
		return die("alloc", "image", ENOMEM);
	memset(g_img, 0xFF, size);

	struct lfs_config cfg = config((uint32_t)block_size, (uint32_t)block_count);
	lfs_t lfs;
	int err;

	if (ls) {
		FILE *f = fopen(ls, "rb");
		if (!f)
			return die("open", ls, errno);
		size_t n = fread(g_img, 1, size, f);
		if (n == size && fgetc(f) != EOF) {
			fclose(f);
			return die("larger than the region", ls, EFBIG);
		}
		fclose(f);
		if ((err = lfs_mount(&lfs, &cfg)) < 0)
			return die("mount", ls, err);
		int ret = list_dir(&lfs, "");
		lfs_unmount(&lfs);
		return ret;
	}

	if ((err = lfs_format(&lfs, &cfg)) < 0 || (err = lfs_mount(&lfs, &cfg)) < 0)
		return die("format", out, err);
	if (dir && copy_dir(&lfs, dir, ""))
		return 1;
	if ((err = lfs_unmount(&lfs)) < 0)
		return die("unmount", out, err);

	size_t used = size;
	while (used > 0) {
		size_t b = used - block_size, i = 0;
		while (i < block_size && g_img[b + i] == 0xFF)
			i++;
		if (i < block_size)
			break;
		used = b;
	}
	FILE *f = fopen(out, "wb");
	if (!f || fwrite(g_img, 1, used, f) != used || fclose(f))
		return die("write", out, errno);
	return 0;
}
