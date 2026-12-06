/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "safefile/safefile.h"

int safefile_tmp_path(const char *path, char *buf, size_t cap) {
	size_t n = strlen(path);

	if (n == 0 || n + sizeof(".tmp") > cap)
		return -ENAMETOOLONG;
	memcpy(buf, path, n);
	memcpy(buf + n, ".tmp", sizeof(".tmp"));
	return 0;
}

/*
 * Best effort, for hosts where a rename is durable only once its directory is synced. littlefs
 * commits a rename by itself, and NuttX can't open a directory as a file. buf holds path and is
 * overwritten.
 */
static void sync_dir(char *buf) {
	char *slash = strrchr(buf, '/');

	if (!slash)
		strcpy(buf, ".");
	else if (slash == buf)
		buf[1] = '\0';
	else
		*slash = '\0';
	int fd = open(buf, O_RDONLY);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
}

int safefile_begin(struct safefile *f, const char *path) {
	f->fd = -1;
	f->err = 0;
	f->path = path;
	f->tmp[0] = '\0';
	int r = safefile_tmp_path(path, f->tmp, sizeof(f->tmp));
	if (r < 0)
		return f->err = r;
	f->fd = open(f->tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (f->fd < 0)
		return f->err = -errno;
	return 0;
}

int safefile_write(struct safefile *f, const void *data, size_t n) {
	const char *p = data;

	while (n && f->err == 0) {
		ssize_t w = write(f->fd, p, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			f->err = w < 0 ? -errno : -EIO;
		else {
			p += w;
			n -= (size_t)w;
		}
	}
	return f->err;
}

void safefile_abort(struct safefile *f) {
	if (f->fd >= 0)
		close(f->fd);
	f->fd = -1;
	if (f->tmp[0])
		unlink(f->tmp);
}

int safefile_commit(struct safefile *f) {
	int r = f->err;

	if (f->fd < 0)
		return r ? r : -EBADF;
	if (r == 0 && fsync(f->fd) < 0)
		r = -errno;
	if (close(f->fd) < 0 && r == 0)
		r = -errno;
	f->fd = -1;
	if (r < 0) {
		unlink(f->tmp);
		return r;
	}
	if (rename(f->tmp, f->path) < 0) {
		struct stat st;
		r = -errno;
		if (stat(f->path, &st) == 0 || errno != ENOENT) {
			unlink(f->tmp);
			return r;
		}
		/* The rename removed path before it failed: the .tmp is the only copy. */
		if (rename(f->tmp, f->path) < 0)
			return r;
	}
	strcpy(f->tmp, f->path);
	sync_dir(f->tmp);
	return 0;
}

int safefile_replace(const char *path, const void *data, size_t n) {
	struct safefile f;

	if (safefile_begin(&f, path) < 0) {
		safefile_abort(&f);
		return f.err;
	}
	safefile_write(&f, data, n);
	return safefile_commit(&f);
}

int safefile_recover(const char *path, safefile_check valid, void *ctx) {
	char tmp[SAFEFILE_PATH_MAX];
	struct stat st;
	int r = safefile_tmp_path(path, tmp, sizeof(tmp));

	if (r < 0)
		return r;
	if (stat(path, &st) == 0) {
		unlink(tmp);
		return SAFEFILE_PRESENT;
	}
	if (errno != ENOENT)
		return -errno;
	if (stat(tmp, &st) < 0)
		return -errno;
	if (!valid(tmp, ctx)) {
		unlink(tmp);
		return -ENOENT;
	}
	if (rename(tmp, path) < 0)
		return -errno;
	strcpy(tmp, path);
	sync_dir(tmp);
	return SAFEFILE_RECOVERED;
}

int safefile_open(const char *path, safefile_check valid, void *ctx) {
	int r = safefile_recover(path, valid, ctx);

	if (r < 0)
		return r;
	int fd = open(path, O_RDONLY);
	return fd < 0 ? -errno : fd;
}
