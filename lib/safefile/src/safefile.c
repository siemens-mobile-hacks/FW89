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

int safefile_mkdirs(const char *dir) {
	char buf[SAFEFILE_PATH_MAX];
	size_t n = strlen(dir);
	struct stat st;

	if (n == 0 || n >= sizeof(buf))
		return -ENAMETOOLONG;
	memcpy(buf, dir, n + 1);
	/* The first component is a mount point (/data): made on an unmounted /data, it would be a
	   node of NuttX's pseudo file system in the way of the next mount (D101). */
	size_t first = buf[0] == '/' ? strcspn(buf + 1, "/") + 1 : 0;
	for (size_t i = first + 1; i <= n; i++) {
		if (buf[i] != '/' && buf[i] != '\0')
			continue;
		char c = buf[i];
		buf[i] = '\0';
		if (mkdir(buf, 0755) < 0 && errno != EEXIST)
			return -errno;
		buf[i] = c;
	}
	if (stat(dir, &st) < 0)
		return -errno;
	return S_ISDIR(st.st_mode) ? 0 : -ENOTDIR;
}

/*
 * Best effort, for hosts where a rename is durable only once its directory is synced. sieffs
 * writes a rename to the flash by itself, and NuttX can't open a directory as a file. buf holds path and is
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
	if (unlink(f->path) < 0 && errno != ENOENT) {
		r = -errno;
		unlink(f->tmp);
		return r;
	}
	/* From here the .tmp is the only copy: a failed rename leaves it for safefile_recover(). */
	if (rename(f->tmp, f->path) < 0) {
		r = -errno;
		if (rename(f->tmp, f->path) < 0)
			return r;
	}
	strcpy(f->tmp, f->path);
	sync_dir(f->tmp);
	return 0;
}

int safefile_replace(const char *path, const void *data, size_t n) {
	struct safefile f;

	if (safefile_begin(&f, path) < 0)
		return f.err;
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
