/* SPDX-License-Identifier: MIT */
#include <fw89/clock.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <fw89/timer.h>

#include "photo.h"

uint64_t camera_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

bool photo_on_card(const char *path) {
	return !strcmp(path, FW89_FOLDER_CARD) || !strncmp(path, FW89_FOLDER_CARD "/", sizeof(FW89_FOLDER_CARD));
}

int photo_folder(const char *location, bool card, const char *name, char *buf, size_t len) {
	struct stat st;
	if (location[0] && (card || !photo_on_card(location)) && !stat(location, &st) &&
	        S_ISDIR(st.st_mode)) {
		snprintf(buf, len, "%s", location);
		return 1;
	}
	snprintf(buf, len, "%s/%s", card ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE, name);
	return location[0] ? -1 : 0;
}

/* A lookup on FAT can scan the whole directory. Collect this second's suffixes in one
 * pass across formats. Slot zero is the name without a suffix. */
static int numbers(const char *folder, const char *stem, unsigned char *used) {
	DIR *dir = opendir(folder);
	if (!dir)
		return -errno;
	size_t len = strlen(stem);
	for (;;) {
		errno = 0;
		struct dirent *entry = readdir(dir);
		if (!entry)
			break;
		const char *name = entry->d_name;
		if (strncasecmp(name, stem, len))
			continue;
		const char *end = name + len;
		int i = 0;
		if (*end == '-') {
			const char *digits = end + 1;
			size_t count = strspn(digits, "0123456789");
			if (!count || count > 4 || *digits == '0')
				continue;
			i = atoi(digits);
			end = digits + count;
		}
		if (*end != '.')
			continue;
		const char *ext = end + 1;
		if (strcasecmp(ext, "jpg") && strcasecmp(ext, "bmp") && strcasecmp(ext, "mp4") &&
		        strcasecmp(ext, "avi"))
			continue;
		used[i / 8] |= 1u << (i % 8);
	}
	int ret = -errno;
	closedir(dir);
	return ret;
}

int photo_create(const char *folder, const char *prefix, const char *ext, char *path) {
	if (mkdir(folder, 0777) < 0 && errno != EEXIST)
		return -errno;
	time_t now = time(NULL);
	if (now == (time_t)-1)
		return -errno;
	struct fw89_date_time t;
	int ret = fw89_local_time_from_unix((uint32_t)now, &t);
	if (ret < 0)
		return ret;
	char stem[sizeof("IMG_20261230_115849")];
	int len = snprintf(stem, sizeof(stem), "%s_%04d%02d%02d_%02d%02d%02d", prefix, t.year, t.month,
	        t.day, t.hour, t.minute, (int)(now % 60));
	if (len < 0 || (size_t)len >= sizeof(stem))
		return -ENAMETOOLONG;

	unsigned char *used = calloc(10000 / 8, 1);
	if (!used)
		return -ENOMEM;
	ret = numbers(folder, stem, used);
	if (ret) {
		free(used);
		return ret;
	}
	ret = -ENOSPC;
	for (int i = 0; i <= 9999; i++) {
		if (used[i / 8] & (1u << (i % 8)))
			continue;
		int n = i ? snprintf(path, PHOTO_PATH_SIZE, "%s/%s-%d.%s", folder, stem, i, ext)
		          : snprintf(path, PHOTO_PATH_SIZE, "%s/%s.%s", folder, stem, ext);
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
