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
	/* Videos count apart from photos; MP4 and AVI share their numbers. */
	char video[PHOTO_PATH_SIZE], avi[PHOTO_PATH_SIZE];
	fd = photo_create(folder, "VID", "mp4", video);
	assert(fd >= 0 && !photo_finish(fd, video, 0) && strstr(video, "/VID_0001.mp4"));
	fd = photo_create(folder, "VID", "avi", avi);
	assert(fd >= 0 && !photo_finish(fd, avi, 0) && strstr(avi, "/VID_0002.avi"));
	assert(!unlink(video) && !unlink(avi));

	/* The save location: a folder of the user's, while it is one. */
	char dir[PHOTO_PATH_SIZE];
	assert(photo_folder("", true, "Pictures", dir, sizeof(dir)) == 0);
	assert(!strcmp(dir, "/card/Pictures"));
	assert(photo_folder("", false, "Videos", dir, sizeof(dir)) == 0);
	assert(!strcmp(dir, "/data/Videos"));
	assert(photo_folder(folder, false, "Pictures", dir, sizeof(dir)) == 1);
	assert(!strcmp(dir, folder));
	/* Numbering goes on in the chosen folder by its own files. */
	fd = photo_create(dir, "IMG", "jpg", third);
	assert(fd >= 0 && !photo_finish(fd, third, 0) && strstr(third, "/IMG_0003.jpg"));
	assert(!unlink(third));
	/* Missing: the default, and the caller says so. */
	assert(photo_folder("camera-missing", true, "Pictures", dir, sizeof(dir)) == -1);
	assert(!strcmp(dir, "/card/Pictures"));
	/* On the card while it is out: the phone's default. */
	assert(photo_folder("/card/Mine", false, "Videos", dir, sizeof(dir)) == -1);
	assert(!strcmp(dir, "/data/Videos"));
	assert(photo_on_card("/card") && photo_on_card("/card/x") && !photo_on_card("/cardx"));
	assert(!unlink(first) && !unlink(second) && !rmdir(folder));
	assert(photo_create("missing-parent/x", "IMG", "jpg", first) == -ENOENT);
	return 0;
}
