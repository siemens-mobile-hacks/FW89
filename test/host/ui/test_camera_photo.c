/* SPDX-License-Identifier: MIT */
#include <fw89/clock.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <fw89/timer.h>

#include "photo.h"

static time_t now = 1798628329; /* 2026-12-30 10:58:49 UTC */

time_t camera_test_time(time_t *out) {
	if (out)
		*out = now;
	return now;
}

int fw89_local_time_from_unix(uint32_t when, struct fw89_date_time *t) {
	time_t local = (time_t)when + 3600;
	struct tm tm;
	assert(gmtime_r(&local, &tm));
	*t = (struct fw89_date_time){.year = tm.tm_year + 1900,
	        .month = tm.tm_mon + 1,
	        .day = tm.tm_mday,
	        .hour = tm.tm_hour,
	        .minute = tm.tm_min};
	return 0;
}

int main(void) {
	char folder[] = "camera-XXXXXX";
	assert(mkdtemp(folder));
	char first[PHOTO_PATH_SIZE], second[PHOTO_PATH_SIZE], third[PHOTO_PATH_SIZE];
	int fd = photo_create(folder, "IMG", "jpg", first);
	assert(fd >= 0 && write(fd, "\xff\xd8\xff\xd9", 4) == 4);
	assert(!photo_finish(fd, first, 0));
	/* Both formats share the same local timestamp and collision suffixes. */
	fd = photo_create(folder, "IMG", "bmp", second);
	assert(fd >= 0 && !photo_finish(fd, second, 0));
	assert(!strcmp(strrchr(first, '/'), "/IMG_20261230_115849.jpg"));
	assert(!strcmp(strrchr(second, '/'), "/IMG_20261230_115849-1.bmp"));
	/* A failed save leaves no file, and its number is free again. */
	fd = photo_create(folder, "IMG", "jpg", third);
	assert(fd >= 0 && !strcmp(strrchr(third, '/'), "/IMG_20261230_115849-2.jpg"));
	assert(photo_finish(fd, third, -ENOSPC) == -ENOSPC && access(third, F_OK) < 0);
	FILE *f = fopen(first, "rb");
	unsigned char data[8];
	assert(f && fread(data, 1, sizeof(data), f) == 4 && data[0] == 0xff && data[3] == 0xd9);
	assert(fclose(f) == 0);
	/* Videos count apart from photos; MP4 and AVI share their numbers. */
	char video[PHOTO_PATH_SIZE], avi[PHOTO_PATH_SIZE];
	fd = photo_create(folder, "VID", "mp4", video);
	assert(fd >= 0 && !photo_finish(fd, video, 0) &&
	        !strcmp(strrchr(video, '/'), "/VID_20261230_115849.mp4"));
	fd = photo_create(folder, "VID", "avi", avi);
	assert(fd >= 0 && !photo_finish(fd, avi, 0) &&
	        !strcmp(strrchr(avi, '/'), "/VID_20261230_115849-1.avi"));
	fd = photo_create(folder, "VID", "mp4", third);
	assert(fd >= 0 && !photo_finish(fd, third, 0));
	assert(!strcmp(strrchr(third, '/'), "/VID_20261230_115849-2.mp4"));
	assert(!unlink(video) && !unlink(avi) && !unlink(third));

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
	assert(fd >= 0 && !photo_finish(fd, third, 0) &&
	        !strcmp(strrchr(third, '/'), "/IMG_20261230_115849-2.jpg"));
	/* Reuse the first gap even when a later suffix exists. */
	assert(!unlink(second));
	fd = photo_create(dir, "IMG", "jpg", second);
	assert(fd >= 0 && !photo_finish(fd, second, 0));
	assert(!strcmp(strrchr(second, '/'), "/IMG_20261230_115849-1.jpg"));
	assert(!unlink(third));

	/* A new second starts over. The local date and time fields are zero-padded. */
	now++;
	fd = photo_create(dir, "IMG", "jpg", third);
	assert(fd >= 0 && !photo_finish(fd, third, 0));
	assert(!strcmp(strrchr(third, '/'), "/IMG_20261230_115850.jpg") && !unlink(third));
	now = 1798758184; /* 2026-12-31 23:03:04 UTC */
	fd = photo_create(dir, "VID", "avi", third);
	assert(fd >= 0 && !photo_finish(fd, third, 0));
	assert(!strcmp(strrchr(third, '/'), "/VID_20270101_000304.avi") && !unlink(third));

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
