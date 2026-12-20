/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "photo.h"

int main(void) {
	char folder[] = "camera-XXXXXX";
	assert(mkdtemp(folder));
	char first[PHOTO_PATH_SIZE], second[PHOTO_PATH_SIZE], third[PHOTO_PATH_SIZE];
	int fd = photo_create(folder, "IMG", "jpg", first);
	assert(fd >= 0 && write(fd, "\xff\xd8\xff\xd9", 4) == 4);
	assert(!photo_finish(fd, first, 0));
	/* Numbers are shared by both formats. */
	fd = photo_create(folder, "IMG", "bmp", second);
	assert(fd >= 0 && !photo_finish(fd, second, 0));
	assert(strstr(first, "/IMG_0001.jpg") && strstr(second, "/IMG_0002.bmp"));
	/* A failed save leaves no file, and its number is free again. */
	fd = photo_create(folder, "IMG", "jpg", third);
	assert(fd >= 0 && strstr(third, "/IMG_0003.jpg"));
	assert(photo_finish(fd, third, -ENOSPC) == -ENOSPC && access(third, F_OK) < 0);
	FILE *f = fopen(first, "rb");
	unsigned char data[8];
	assert(f && fread(data, 1, sizeof(data), f) == 4 && data[0] == 0xff && data[3] == 0xd9);
	assert(fclose(f) == 0);
	/* Videos count apart from photos. */
	char video[PHOTO_PATH_SIZE];
	fd = photo_create(folder, "VID", "mp4", video);
	assert(fd >= 0 && !photo_finish(fd, video, 0) && strstr(video, "/VID_0001.mp4"));
	assert(!unlink(video));
	assert(!unlink(first) && !unlink(second) && !rmdir(folder));
	assert(photo_create("missing-parent/x", "IMG", "jpg", first) == -ENOENT);
	return 0;
}
