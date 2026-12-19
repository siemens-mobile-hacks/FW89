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
	int fd = photo_create(folder, "jpg", first);
	assert(fd >= 0 && write(fd, "\xff\xd8\xff\xd9", 4) == 4);
	assert(!photo_finish(fd, first, 0));
	/* Numbers are shared by both formats. */
	fd = photo_create(folder, "bmp", second);
	assert(fd >= 0 && !photo_finish(fd, second, 0));
	assert(strstr(first, "/IMG_0001.jpg") && strstr(second, "/IMG_0002.bmp"));
	/* A failed save leaves no file, and its number is free again. */
	fd = photo_create(folder, "jpg", third);
	assert(fd >= 0 && strstr(third, "/IMG_0003.jpg"));
	assert(photo_finish(fd, third, -ENOSPC) == -ENOSPC && access(third, F_OK) < 0);
	FILE *f = fopen(first, "rb");
	unsigned char data[8];
	assert(f && fread(data, 1, sizeof(data), f) == 4 && data[0] == 0xff && data[3] == 0xd9);
	assert(fclose(f) == 0);
	assert(!unlink(first) && !unlink(second) && !rmdir(folder));
	assert(photo_create("missing-parent/x", "jpg", first) == -ENOENT);
	return 0;
}
