/* SPDX-License-Identifier: MIT */
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "reader.h"

struct writer {
	struct archive *a;
	bool (*cancel)(void *);
	void *ctx;
	unsigned count;
	size_t left;
	char path[512];
	const char *relative, *dest;
	char buffer[8192];
};

/* Why libarchive couldn't write. */
static int unwritable(struct archive *a) {
	int err = archive_errno(a);
	return err == ENOSPC || err == EROFS || err == ENODEV ? -err : -EIO;
}

static int pack_file(struct writer *w, off_t size) {
	int fd = open(w->path, O_RDONLY);
	if (fd < 0)
		return -errno;
	int err = 0;
	while (size > 0) {
		if (w->cancel && w->cancel(w->ctx)) {
			err = -ECANCELED;
			break;
		}
		ssize_t n = read(fd, w->buffer, sizeof(w->buffer));
		if (n <= 0 || n > size) {
			err = -EIO;
			break;
		}
		if (archive_write_data(w->a, w->buffer, (size_t)n) != n) {
			err = unwritable(w->a);
			break;
		}
		size -= n;
	}
	close(fd);
	return err;
}

static int pack(struct writer *w, unsigned depth) {
	if (!strcmp(w->path, w->dest))
		return -EINVAL;
	if (w->cancel && w->cancel(w->ctx))
		return -ECANCELED;
	if (depth > 16)
		return -ELOOP;
	if (++w->count > 2048)
		return -E2BIG;
	struct stat st;
	if (lstat(w->path, &st))
		return -errno;
	bool dir = S_ISDIR(st.st_mode);
	if (!dir && !S_ISREG(st.st_mode))
		return -EINVAL;
	if (!dir && (uint64_t)st.st_size > w->left)
		return -EFBIG;
	struct archive_entry *e = archive_entry_new();
	if (!e)
		return -ENOMEM;
	archive_entry_set_pathname(e, w->relative);
	archive_entry_set_mode(e, dir ? AE_IFDIR | 0755 : AE_IFREG | 0644);
	archive_entry_set_size(e, dir ? 0 : st.st_size);
	archive_entry_set_mtime(e, st.st_mtime, 0);
	int r = archive_write_header(w->a, e);
	archive_entry_free(e);
	if (r != ARCHIVE_OK)
		return unwritable(w->a);
	if (!dir) {
		w->left -= (size_t)st.st_size;
		return pack_file(w, st.st_size);
	}
	DIR *dp = opendir(w->path);
	if (!dp)
		return -errno;
	size_t n = strlen(w->path);
	for (;;) {
		errno = 0;
		struct dirent *de = readdir(dp);
		if (!de) {
			r = -errno;
			break;
		}
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (snprintf(w->path + n, sizeof(w->path) - n, "/%s", de->d_name) >=
		        (int)(sizeof(w->path) - n)) {
			r = -ENAMETOOLONG;
			break;
		}
		r = pack(w, depth + 1);
		w->path[n] = 0;
		if (r)
			break;
	}
	closedir(dp);
	return r;
}

/* Packs the entries of the directory at lines, a name on each line after it. */
static int pack_lines(struct writer *w, const char *lines) {
	size_t dir = strcspn(lines, "\n");
	const char *name = lines + dir;
	bool absolute = dir == 2 && lines[0] == '@';
	if (absolute)
		dir = 0;
	while (*name) {
		size_t n = strcspn(++name, "\n");
		if (!n || dir + n >= sizeof(w->path))
			return n ? -ENAMETOOLONG : -EINVAL;
		memcpy(w->path, lines, dir);
		memcpy(w->path + dir, name, n);
		w->path[dir + n] = 0;
		w->relative = w->path + dir;
		if (absolute) {
			if (*w->path != '/' || strstr(w->path, "/../") || strstr(w->path, "/./") ||
			        strstr(w->path, "//"))
				return -EINVAL;
			w->relative = strrchr(w->path, '/') + 1;
			if (!*w->relative || !strcmp(w->relative, "..") || !strcmp(w->relative, "."))
				return -EINVAL;
		}
		int r = pack(w, 0);
		if (r)
			return r;
		name += n;
	}
	return 0;
}

int archive_pack(const char *path, bool (*cancel)(void *), void *ctx) {
	char dest[512];
	const char *lines = path ? strchr(path, '\n') : NULL;
	if (!path || !*path || (lines ? !strchr(lines + 1, '\n') : path[strlen(path) - 1] == '/'))
		return -EINVAL;
	int len = lines ? (int)(lines - path) : (int)strlen(path);
	if (snprintf(dest, sizeof(dest), "%.*s%s", len, path, lines ? "" : ".zip") >= (int)sizeof(dest))
		return -ENAMETOOLONG;
	char level[2] = {0};
	if (lines && lines[1] == '@') {
		if (lines[2] < '0' || lines[2] > '9' || lines[3] != '\n')
			return -EINVAL;
		level[0] = lines[2];
	}
	int fd = open(dest, O_WRONLY | O_EXCL | O_CREAT, 0644);
	if (fd < 0)
		return -errno;
	struct writer w = {.dest = dest,
	        .a = archive_write_new(),
	        .cancel = cancel,
	        .ctx = ctx,
	        .left = 128 * 1024 * 1024};
	int r = -ENOMEM;
	if (w.a) {
		if (!lines) {
			strcpy(w.path, path);
			const char *base = strrchr(w.path, '/');
			w.relative = base ? base + 1 : w.path;
		}
		r = -EIO;
		if (archive_write_set_format_zip(w.a) == ARCHIVE_OK &&
		        archive_write_set_format_option(w.a, "zip", "hdrcharset", "UTF-8") == ARCHIVE_OK &&
		        (!level[0] || archive_write_set_format_option(
		                              w.a, "zip", "compression-level", level) == ARCHIVE_OK) &&
		        archive_write_open_fd(w.a, fd) == ARCHIVE_OK) {
			r = lines ? pack_lines(&w, lines + 1) : pack(&w, 0);
			if (archive_write_close(w.a) != ARCHIVE_OK && !r)
				r = unwritable(w.a);
		}
		archive_write_free(w.a);
	}
	if (close(fd) && !r)
		r = -errno;
	if (r)
		unlink(dest);
	return r;
}
