/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "photo.h"

static bool taken(const char *folder, const char *prefix, int i) {
	static const char *const exts[] = {"jpg", "bmp", "mp4"};
	char path[PHOTO_PATH_SIZE];
	for (unsigned e = 0; e < sizeof(exts) / sizeof(exts[0]); e++) {
		snprintf(path, sizeof(path), "%s/%s_%04d.%s", folder, prefix, i, exts[e]);
		if (!access(path, F_OK))
			return true;
	}
	return false;
}

int photo_create(const char *folder, const char *prefix, const char *ext, char *path) {
	if (mkdir(folder, 0777) < 0 && errno != EEXIST)
		return -errno;
	for (int i = 1; i <= 9999; i++) {
		int n = snprintf(path, PHOTO_PATH_SIZE, "%s/%s_%04d.%s", folder, prefix, i, ext);
		if (n < 0 || n >= PHOTO_PATH_SIZE)
			return -ENAMETOOLONG;
		if (taken(folder, prefix, i))
			continue;
		int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
		if (fd >= 0)
			return fd;
		if (errno != EEXIST)
			return -errno;
	}
	return -ENOSPC;
}

int photo_finish(int fd, const char *path, int ret) {
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (ret)
		unlink(path);
	return ret;
}
