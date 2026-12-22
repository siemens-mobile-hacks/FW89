/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

#include <safefile/safefile.h>

#include "config.h"

struct defaults {
	const char *text;
	size_t len;
};

static bool digit(char c) {
	return c >= '0' && c <= '9';
}

/* Whether the n bytes at a are the start of the default, whatever its IMEI, with "no" before
 * location-updating or without it (it follows the session). */
static bool starts_default(const char *a, size_t n, const struct defaults *d) {
	static const char no[] = " no location-updating", yes[] = " location-updating";
	size_t i = 0, j = 0;

	while (i < n && j < d->len) {
		if (j && d->text[j - 1] == '\n') {
			bool d_no = !strncmp(d->text + j, no, sizeof(no) - 1);
			bool d_yes = !strncmp(d->text + j, yes, sizeof(yes) - 1);
			if (d_no || d_yes) {
				size_t left = n - i;
				size_t ln = left < sizeof(no) - 1 ? left : sizeof(no) - 1;
				size_t ly = left < sizeof(yes) - 1 ? left : sizeof(yes) - 1;
				if (!strncmp(a + i, no, ln))
					i += ln;
				else if (!strncmp(a + i, yes, ly))
					i += ly;
				else
					return false;
				j += d_no ? sizeof(no) - 1 : sizeof(yes) - 1;
				continue;
			}
		}
		if (a[i] != d->text[j] && !(digit(a[i]) && digit(d->text[j])))
			return false;
		i++;
		j++;
	}
	return i == n && j < d->len;
}

/* Older versions wrote the default in place, so a power cut could leave its first part. Only
 * that is not a configuration: any other text may be the user's own. */
static bool complete(const char *path, void *ctx) {
	static char text[2048]; /* fw89_main's stack is small */
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return false;
	ssize_t n = read(fd, text, sizeof(text) - 1);
	close(fd);
	return n > 0 && !starts_default(text, (size_t)n, ctx);
}

int telephony_config_prepare(const char *path, const char *text, size_t len) {
	struct defaults d = {text, len};
	char dir[SAFEFILE_PATH_MAX];
	int ret = safefile_recover(path, complete, &d);

	if (ret < 0 && ret != -ENOENT)
		return ret;
	if (ret >= 0) {
		if (access(path, R_OK) != 0)
			return -errno;
		if (complete(path, &d))
			return TELEPHONY_CONFIG_KEPT;
	}
	const char *slash = strrchr(path, '/');
	if (slash && slash != path && (size_t)(slash - path) < sizeof(dir)) {
		memcpy(dir, path, (size_t)(slash - path));
		dir[slash - path] = '\0';
		ret = safefile_mkdirs(dir);
		if (ret < 0)
			return ret;
	}
	ret = safefile_replace(path, text, len);
	return ret < 0 ? ret : TELEPHONY_CONFIG_WRITTEN;
}
