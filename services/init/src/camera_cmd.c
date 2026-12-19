/* SPDX-License-Identifier: MIT */
/*
 * "fw89 camera-dump [SIZE]": one raw frame of a still size's CIF mode (0 1280x1024, 1 640x480,
 * 2 320x240 (default), 3 160x120, 4 240x320) with the CIF's and the sensor's registers, to
 * /card/fw89var/camera/ (or /data/fw89var/camera/ without a card); third_party/siecamera's
 * tools/siecamera_raw.py renders it. Works while the Camera is open.
 * "fw89 camera-bench": encode time of every still size from a synthetic frame, no camera needed.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <siecamera.h>
#include <platform/camera.h>
#include <platform/paths.h>

#include "debug_cmd.h"

static int write_fd(void *ctx, const void *data, size_t n) {
	int fd = *(int *)ctx;
	for (const char *p = data; n;) {
		ssize_t done = write(fd, p, n);
		if (done <= 0)
			return done < 0 ? -errno : -EIO;
		p += done;
		n -= (size_t)done;
	}
	return 0;
}

/* The next free dump-NNN file on the card, else on /data. Without a card, mkdir under /card
   makes only pseudo-file-system nodes, so only the open shows which root works. */
static int dump_create(unsigned size, char *path, size_t len) {
	static const char *const roots[] = {FW89_CARD_VAR, FW89_VAR};
	int fd = -ENOENT;
	for (unsigned r = 0; r < 2 && fd < 0; r++) {
		char dir[40];
		snprintf(dir, sizeof(dir), "%s/camera", roots[r]);
		mkdir(roots[r], 0777);
		mkdir(dir, 0777);
		for (unsigned i = 1; i < 1000; i++) {
			snprintf(path, len, "%s/dump-%03u-%ux%u.raw", dir, i, camera_sizes[size].width,
			        camera_sizes[size].height);
			fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
			if (fd >= 0 || errno != EEXIST)
				break;
		}
		if (fd < 0)
			fd = -errno;
	}
	return fd;
}

static int dump_cmd(int argc, char *argv[]) {
	unsigned size = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 2;
	if (size >= CAMERA_SIZES) {
		printf("camera-dump: FAIL size 0..%u\n", CAMERA_SIZES - 1);
		return -EINVAL;
	}
	char path[96];
	int fd = dump_create(size, path, sizeof(path));
	if (fd < 0) {
		printf("camera-dump: FAIL %d creating %s\n", fd, path);
		return fd;
	}
	int ret = camera_dump(size, write_fd, &fd);
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (ret) {
		unlink(path);
		printf("camera-dump: FAIL %d\n", ret);
	} else {
		printf("camera-dump: %s\n", path);
	}
	return ret;
}

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int count(void *ctx, const void *data, size_t n) {
	(void)data;
	*(size_t *)ctx += n;
	return 0;
}

/* A frame in the CIF's format 2: a luma ramp with chroma bands, enough detail to cost what a
   photo costs to encode. */
static void synthetic(uint8_t *buf, unsigned w, unsigned h) {
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *row = buf + (size_t)p * 3 * w;
		for (unsigned x = 0; x < w; x++)
			row[x] = (uint8_t)(x * 7 + p * 3 + ((x ^ p) & 16));
		for (unsigned x = 0; x < 2 * w; x++)
			row[w + x] = x % 32 < 16 ? (uint8_t)(x * 5 + p) : (uint8_t)(96 + (x / 32 + p) % 64);
	}
}

static int bench_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	uint8_t *frame = malloc(1280 * 1024 * 3 / 2);
	if (!frame) {
		printf("camera-bench: FAIL no memory for a 1280x1024 frame\n");
		return -ENOMEM;
	}
	int ret = 0;
	for (unsigned i = 0; !ret && i < CAMERA_SIZES; i++) {
		const struct camera_size *s = &camera_sizes[i];
		struct siecamera_geometry g;
		siecamera_geometry(&siecamera_modes[s->mode], 1280, 1024, &g);
		synthetic(frame, g.width, g.height);
		struct siecamera_image im = {
		        {frame, g.width, g.height, false}, s->half, s->x, s->y, s->width, s->height};
		size_t work_size = siecamera_jpeg_work(&im), bytes = 0;
		void *work = malloc(work_size);
		uint64_t start = now_us();
		ret = work ? siecamera_jpeg(&im, 80, count, &bytes, work) : -ENOMEM;
		uint64_t jpeg = now_us() - start;
		free(work);
		/* BMP: the same strip conversion, rows to BGR. */
		uint8_t *rows = malloc(3u * s->width + SIECAMERA_IMAGE_WORK(g.width) + 6u * s->width);
		start = now_us();
		for (unsigned p = 0; rows && p < s->height / 2u; p++) {
			uint8_t *y0 = rows, *y1 = y0 + s->width, *cb = y1 + s->width, *cr = cb + s->width / 2;
			uint8_t *scratch = cr + s->width / 2, *bgr = scratch + SIECAMERA_IMAGE_WORK(g.width);
			siecamera_image_pair(&im, p, y0, y1, cb, cr, scratch);
			siecamera_bgr_row(y0, cb, cr, s->width, bgr);
			siecamera_bgr_row(y1, cb, cr, s->width, bgr + 3 * s->width);
		}
		uint64_t bmp = now_us() - start;
		free(rows);
		printf("camera-bench: %ux%u from %ux%u: JPEG q80 %lu ms %lu bytes (work %lu), BMP %lu ms, "
		       "frame %lu bytes\n",
		        s->width, s->height, g.width, g.height, (unsigned long)(jpeg / 1000),
		        (unsigned long)bytes, (unsigned long)work_size, (unsigned long)(bmp / 1000),
		        (unsigned long)siecamera_frame_bytes(&g));
	}
	free(frame);
	printf("camera-bench: %s\n", ret ? "FAIL" : "PASS");
	return ret;
}

int camera_cmd(int argc, char *argv[]) {
	if (argc >= 1 && !strcmp(argv[0], "camera-dump"))
		return dump_cmd(argc, argv);
	return bench_cmd(argc, argv);
}
