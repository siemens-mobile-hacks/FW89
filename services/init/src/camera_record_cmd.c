/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/system/camera.h>

#include "debug_cmd.h"

#define SCREEN_WIDTH  240
#define SCREEN_HEIGHT 196

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* "fw89 camera-record SECONDS [SIZE] [test|camera] [PREVIEW] [mp4|avi] [ZOOMS]": a recording to
   /card/Videos/VID_NNNN.mp4 or .avi (or /data/Videos) through the Camera's pipeline, from the
   camera or the test pattern, with the viewfinder every PREVIEW-th picture (0, the default:
   none); avi: Motion JPEG and IMA ADPCM (FW89_RECORD_AVI). ZOOMS: the zoom steps (0 to 6) one
   after the other, each for the same part of the time; the pictures they were set before are
   printed at the end. */
int camera_record_cmd(int argc, char *argv[]) {
	unsigned seconds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 5;
	unsigned size = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
	bool test = argc > 3 && !strcmp(argv[3], "test");
	unsigned every = argc > 4 ? (unsigned)strtoul(argv[4], NULL, 0) : 0;
	bool avi = argc > 5 && !strcmp(argv[5], "avi");
	const char *zooms = argc > 6 ? argv[6] : "0";
	unsigned steps = (unsigned)strlen(zooms), at = 0;
	uint16_t before[64];
	if (!steps || steps > 64)
		return -EINVAL;
	uint16_t *rgb = every ? malloc(SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(*rgb)) : NULL;
	if (every && !rgb) {
		printf("camera-record: FAIL no memory\n");
		return -ENOMEM;
	}
	char path[64];
	int fd = -ENOENT;
	static const char *const dirs[] = {"/card/Videos", "/data/Videos"};
	for (unsigned d = 0; d < 2 && fd < 0; d++) {
		mkdir(dirs[d], 0777);
		for (unsigned i = 1; i < 10000; i++) {
			snprintf(path, sizeof(path), "%s/VID_%04u.%s", dirs[d], i, avi ? "avi" : "mp4");
			fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
			if (fd >= 0 || errno != EEXIST)
				break;
		}
		if (fd < 0)
			fd = -errno;
	}
	if (fd < 0) {
		free(rgb);
		printf("camera-record: FAIL %d creating a file\n", fd);
		return fd;
	}
	bool camera = !test && !fw89_camera_open();
	unsigned flags = (test ? FW89_RECORD_TEST : 0) | (avi ? FW89_RECORD_AVI : 0);
	int ret = test || camera ? fw89_camera_record_start(size, fd, flags) : -ENODEV;
	if (!ret && camera)
		ret = fw89_camera_aim(true, size, 0);
	uint64_t start = now_us(), passed = 0;
	for (unsigned frame = 0; !ret && passed < seconds * 1000000ull; frame++) {
		for (; at < steps && passed * steps >= at * (seconds * 1000000ull); at++) {
			before[at] = (uint16_t)frame;
			if (camera)
				ret = fw89_camera_aim(true, size, (unsigned)(zooms[at] - '0'));
		}
		if (!ret)
			ret = fw89_camera_record_view(
			        every && frame % every == 0 ? rgb : NULL, SCREEN_WIDTH, SCREEN_HEIGHT);
		passed = now_us() - start;
	}
	free(rgb);
	if (camera && steps > 1) {
		printf("camera-record: zoom");
		for (unsigned i = 0; i < at; i++)
			printf(" %c@%u", zooms[i], before[i]);
		printf("\n");
	}
	int sound = fw89_camera_record_sound();
	uint32_t ms = 0, pictures = 0;
	uint64_t bytes = 0;
	fw89_camera_record_progress(&ms, &bytes, &pictures);
	int stop = fw89_camera_record_stop();
	if (!ret)
		ret = stop;
	if (camera)
		fw89_camera_close();
	if (close(fd) < 0 && !ret)
		ret = -errno;
	printf("camera-record: %s %u pictures in %lu ms (%lu.%lu frames/s), %lu bytes, sound %d\n",
	        path, (unsigned)pictures, (unsigned long)ms,
	        ms ? (unsigned long)(pictures * 1000ul / ms) : 0ul,
	        ms ? (unsigned long)(pictures * 10000ul / ms % 10) : 0ul, (unsigned long)bytes, sound);
	printf("camera-record: %s %d\n", ret ? "FAIL" : "PASS", ret);
	return ret;
}
