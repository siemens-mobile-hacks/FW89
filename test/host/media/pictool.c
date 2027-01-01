/* SPDX-License-Identifier: MIT */
/*
 * The picture decoders on the host (mediad/picture.h), for test_pictures.py:
 *   pictool probe FILE                       format flags frames w h turns, or the error
 *   pictool probe-still FILE                 the same of pic_probe_still
 *   pictool decode FILE MAXW MAXH OUT.ppm [FRAMES] [BG] [OPEN_FLAGS] [X,Y,W,H]
 *                                            the copy (after FRAMES-1 pic_next calls) as PPM;
 *                                            prints its size, flags and the decode's peak heap;
 *                                            OPEN_FLAGS pic_opts.flags, X,Y,W,H its crop
 *   pictool decode-mem FILE ...              the same through pic_open_mem on the file's bytes
 *   pictool cancel FILE [OPEN_FLAGS]         cancels at the first progress call
 *   pictool fuzz FILE ITERATIONS SEED WORK   decodes mutated copies of FILE (written to WORK)
 * Errors print as "pictool: error N" (a negative errno) with exit status 1. The bytes read from
 * files go to stderr ("read N").
 */
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "mediad/picture.h"

static atomic_ulong bytes_read; /* also by the thread that reads ahead */

ssize_t __real_pread(int fd, void *buf, size_t n, off_t at);
ssize_t __wrap_pread(int fd, void *buf, size_t n, off_t at);
ssize_t __wrap_pread(int fd, void *buf, size_t n, off_t at) {
	ssize_t r = __real_pread(fd, buf, n, at);
	if (r > 0)
		atomic_fetch_add(&bytes_read, (unsigned long)r);
	return r;
}

static void print_read(void) {
	fprintf(stderr, "read %lu\n", atomic_load(&bytes_read));
}

static int fail(int err) {
	printf("pictool: error %d\n", err);
	return 1;
}

static bool cancel_at_once(void *ctx, unsigned permille) {
	(void)ctx;
	(void)permille;
	return false;
}

static int write_ppm(const char *path, const struct pic *p) {
	FILE *f = fopen(path, "wb");
	if (!f)
		return -errno;
	fprintf(f, "P6\n%u %u\n255\n", (unsigned)p->w, (unsigned)p->h);
	for (size_t i = 0; i < (size_t)p->w * p->h; i++) {
		uint16_t c = p->px[i];
		uint8_t r = c >> 11, g = c >> 5 & 63, b = c & 31;
		uint8_t rgb[3] = {
		        (uint8_t)(r << 3 | r >> 2), (uint8_t)(g << 2 | g >> 4), (uint8_t)(b << 3 | b >> 2)};
		fwrite(rgb, 1, 3, f);
	}
	return fclose(f) ? -EIO : 0;
}

static uint32_t rnd(uint32_t *s) {
	*s ^= *s << 13;
	*s ^= *s >> 17;
	*s ^= *s << 5;
	return *s;
}

static int fuzz(const char *path, long n, uint32_t seed, const char *work) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return fail(-errno);
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *orig = malloc((size_t)size + 1), *buf = malloc((size_t)size + 1);
	if (!orig || !buf || fread(orig, 1, (size_t)size, f) != (size_t)size)
		return fail(-EIO);
	fclose(f);
	long ok = 0;
	for (long i = 0; i < n; i++) {
		memcpy(buf, orig, (size_t)size);
		long len = size;
		unsigned edits = 1 + rnd(&seed) % 8;
		for (unsigned e = 0; e < edits; e++) {
			uint32_t at = rnd(&seed) % (uint32_t)len;
			switch (rnd(&seed) % 4) {
				case 0:
					buf[at] = (uint8_t)rnd(&seed);
					break;
				case 1:
					buf[at] ^= (uint8_t)(1u << rnd(&seed) % 8);
					break;
				case 2:
					buf[at] = rnd(&seed) & 1 ? 0xFF : 0;
					break;
				default:
					if (at > 8)
						len = at; /* cut short */
					break;
			}
		}
		FILE *w = fopen(work, "wb");
		if (!w || fwrite(buf, 1, (size_t)len, w) != (size_t)len || fclose(w))
			return fail(-EIO);
		struct pic_info info;
		pic_probe(work, &info);
		struct pic_opts o = {.max_w = 176, .max_h = 176, .bg = 0x808080};
		struct pic *p;
		if (pic_open(work, &o, &p) == 0) {
			for (int k = 0; k < 3; k++)
				pic_next(p);
			pic_close(p);
			ok++;
		}
	}
	free(orig);
	free(buf);
	printf("pictool: fuzz %ld decoded of %ld\n", ok, n);
	return 0;
}

int main(int argc, char *argv[]) {
	atexit(print_read);
	if (argc == 3 && (!strcmp(argv[1], "probe") || !strcmp(argv[1], "probe-still"))) {
		struct pic_info i;
		int ret = argv[1][5] ? pic_probe_still(argv[2], &i) : pic_probe(argv[2], &i);
		if (ret)
			return fail(ret);
		printf("pictool: format %u flags %u frames %u size %ux%u turns %u\n", i.format, i.flags,
		        i.frames, (unsigned)i.w, (unsigned)i.h, i.turns);
		return 0;
	}
	if (argc >= 6 && (!strcmp(argv[1], "decode") || !strcmp(argv[1], "decode-mem"))) {
		struct pic_opts o = {.max_w = (uint32_t)atoi(argv[3]),
		        .max_h = (uint32_t)atoi(argv[4]),
		        .bg = argc > 7 ? (uint32_t)strtoul(argv[7], NULL, 16) : 0xFFFFFF,
		        .flags = argc > 8 ? (uint32_t)atoi(argv[8]) : 0};
		if (argc > 9 &&
		        sscanf(argv[9], "%u,%u,%u,%u", &o.crop.x, &o.crop.y, &o.crop.w, &o.crop.h) != 4)
			return fail(-EINVAL);
		struct pic *p;
		uint8_t *mem = NULL;
		int ret;
		if (!strcmp(argv[1], "decode-mem")) {
			FILE *f = fopen(argv[2], "rb");
			long size = -1;
			if (f && fseek(f, 0, SEEK_END) == 0)
				size = ftell(f);
			if (size <= 0 || fseek(f, 0, SEEK_SET) != 0 || !(mem = malloc((size_t)size)) ||
			        fread(mem, 1, (size_t)size, f) != (size_t)size)
				return fail(-EIO);
			fclose(f);
			ret = pic_open_mem(mem, (size_t)size, &o, &p);
		} else {
			ret = pic_open(argv[2], &o, &p);
		}
		if (ret) {
			free(mem);
			return fail(ret);
		}
		int frames = argc > 6 ? atoi(argv[6]) : 1;
		for (int k = 1; k < frames && !ret; k++)
			ret = pic_next(p);
		if (!ret)
			ret = write_ppm(argv[5], p);
		if (!ret)
			printf("pictool: decoded %ux%u frame %u delay %u flags %u peak %u\n", (unsigned)p->w,
			        (unsigned)p->h, (unsigned)p->frame, (unsigned)p->delay_ms,
			        (unsigned)p->info.flags, (unsigned)p->mem_peak);
		pic_close(p);
		free(mem);
		return ret ? fail(ret) : 0;
	}
	if ((argc == 3 || argc == 4) && !strcmp(argv[1], "cancel")) {
		struct pic_opts o = {.max_w = 176,
		        .max_h = 176,
		        .progress = cancel_at_once,
		        .flags = argc > 3 ? (uint32_t)atoi(argv[3]) : 0};
		struct pic *p;
		int ret = pic_open(argv[2], &o, &p);
		if (!ret)
			pic_close(p);
		return ret ? fail(ret) : 0;
	}
	if (argc == 6 && !strcmp(argv[1], "fuzz"))
		return fuzz(argv[2], atol(argv[3]), (uint32_t)strtoul(argv[4], NULL, 0) | 1, argv[5]);
	fprintf(stderr,
	        "usage: pictool probe[-still] FILE | decode[-mem] FILE MAXW MAXH OUT.ppm [FRAMES] [BG] | "
	        "cancel FILE [OPEN_FLAGS] | fuzz FILE N SEED WORK\n");
	return 2;
}
