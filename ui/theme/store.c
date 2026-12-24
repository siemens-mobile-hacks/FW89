/* SPDX-License-Identifier: MIT */
#include "ui/theme_store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHUNK 4096

/* The id in a file name, "ID<suffix>" or "ID<suffix>.tmp". */
static bool id_of(const char *name, const char *suffix, char *id, size_t size) {
	size_t n = strlen(name), k = strlen(suffix);
	if (n > 4 && !strcmp(name + n - 4, ".tmp"))
		n -= 4;
	if (n <= k || n - k >= size || memcmp(name + n - k, suffix, k))
		return false;
	memcpy(id, name, n - k);
	id[n - k] = '\0';
	return true;
}

unsigned ui_store_ids(
        const char *dir, const char *suffix, char *ids, size_t id_size, unsigned max) {
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	unsigned n = 0;
	struct dirent *e;
	while (n < max && (e = readdir(d))) {
		char *id = ids + n * id_size;
		bool known = !id_of(e->d_name, suffix, id, id_size);
		for (unsigned i = 0; !known && i < n; i++)
			known = !strcmp(ids + i * id_size, id);
		n += !known;
	}
	closedir(d);
	return n;
}

static int copy(int from, int to) {
	char *buf = malloc(CHUNK);
	int ret = buf ? 0 : -ENOMEM;
	while (!ret) {
		ssize_t n = read(from, buf, CHUNK);
		if (n == 0)
			break;
		if (n < 0 && errno != EINTR)
			ret = -errno;
		for (ssize_t at = 0; !ret && at < n;) {
			ssize_t put = write(to, buf + at, (size_t)(n - at));
			if (put > 0)
				at += put;
			else if (put == 0 || errno != EINTR)
				ret = put ? -errno : -EIO;
		}
	}
	free(buf);
	return ret;
}

int ui_store_export(const char *from, const char *folder, const char *id, const char *suffix,
        char *path, size_t len) {
	int in = open(from, O_RDONLY), out = -1;
	if (in < 0)
		return -errno;
	for (unsigned n = 1; out < 0 && n < 100; n++) {
		char number[12] = "";
		if (n > 1)
			snprintf(number, sizeof(number), "-%u", n);
		if ((size_t)snprintf(path, len, "%s/%s%s%s", folder, id, number, suffix) >= len) {
			errno = ENAMETOOLONG;
			break;
		}
		out = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (out < 0 && errno != EEXIST)
			break;
	}
	int ret = out < 0 ? -errno : copy(in, out);
	close(in);
	if (out >= 0) {
		if (close(out) < 0 && !ret)
			ret = -errno;
		if (ret)
			unlink(path);
	}
	return ret;
}
