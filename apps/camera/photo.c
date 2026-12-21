/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fs.h>

#include "photo.h"

bool photo_on_card(const char *path) {
	return !strcmp(path, FW89_DIR_CARD) || !strncmp(path, FW89_DIR_CARD "/", sizeof(FW89_DIR_CARD));
}

int photo_folder(const char *location, bool card, const char *name, char *buf, size_t len) {
	struct stat st;
	if (location[0] && (card || !photo_on_card(location)) && !stat(location, &st) &&
	        S_ISDIR(st.st_mode)) {
		snprintf(buf, len, "%s", location);
		return 1;
	}
	snprintf(buf, len, "%s/%s", card ? FW89_DIR_CARD : FW89_DIR_DATA, name);
	return location[0] ? -1 : 0;
}

/* A lookup on FAT can scan the whole directory. Record all occupied numbers
 * in one pass, sharing numbers across formats but keeping IMG and VID apart. */
static int numbers(const char *folder, const char *prefix, unsigned char *used) {
	DIR *dir = opendir(folder);
	if (!dir)
		return -errno;
	size_t len = strlen(prefix);
	for (;;) {
		errno = 0;
		struct dirent *entry = readdir(dir);
		if (!entry)
			break;
		const char *name = entry->d_name;
		if (strlen(name) != len + 9 || strncasecmp(name, prefix, len) || name[len] != '_')
			continue;
		const char *n = name + len + 1;
		if (strspn(n, "0123456789") != 4 || n[4] != '.')
			continue;
		const char *ext = n + 5;
		if (strcasecmp(ext, "jpg") && strcasecmp(ext, "bmp") && strcasecmp(ext, "mp4") &&
		        strcasecmp(ext, "avi"))
			continue;
		int i = atoi(n);
		used[i / 8] |= 1u << (i % 8);
	}
	int ret = -errno;
	closedir(dir);
	return ret;
}

int photo_create(const char *folder, const char *prefix, const char *ext, char *path) {
	if (mkdir(folder, 0777) < 0 && errno != EEXIST)
		return -errno;
	unsigned char *used = calloc(10000 / 8, 1);
	if (!used)
		return -ENOMEM;
	int ret = numbers(folder, prefix, used);
	if (ret) {
		free(used);
		return ret;
	}
	ret = -ENOSPC;
	for (int i = 1; i <= 9999; i++) {
		if (used[i / 8] & (1u << (i % 8)))
			continue;
		int n = snprintf(path, PHOTO_PATH_SIZE, "%s/%s_%04d.%s", folder, prefix, i, ext);
		if (n < 0 || n >= PHOTO_PATH_SIZE) {
			ret = -ENAMETOOLONG;
			break;
		}
		int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
		if (fd >= 0 || errno != EEXIST) {
			ret = fd >= 0 ? fd : -errno;
			break;
		}
	}
	free(used);
	return ret;
}

int photo_finish(int fd, const char *path, int ret) {
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (ret)
		unlink(path);
	return ret;
}
