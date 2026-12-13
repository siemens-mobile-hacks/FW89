/* SPDX-License-Identifier: MIT */
#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "reader.h"

#define OUTPUT_LIMIT (128 * 1024 * 1024)
#define ENTRY_LIMIT  2048

static bool safe(const char *name) {
	if (!name || !*name || strpbrk(name, "\\:"))
		return false;
	for (const char *p = name; *p;) {
		size_t n = strcspn(p, "/");
		if (!n || p[n - 1] == '.' || p[n - 1] == ' ')
			return false;
		for (size_t i = 0; i < n; i++)
			if ((unsigned char)p[i] < 32)
				return false;
		p += n;
		if (*p)
			p++;
	}
	return true;
}

static int extract(struct archive *a, const char *dest, const char *name, bool dir, size_t *left,
        bool (*cancel)(void *), void *ctx) {
	char path[256];
	if (snprintf(path, sizeof(path), "%s/%s", dest, name) >= (int)sizeof(path))
		return -ENAMETOOLONG;
	if (dir && path[strlen(path) - 1] == '/')
		path[strlen(path) - 1] = 0;
	for (char *p = path + strlen(dest) + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		if (mkdir(path, 0755) && errno != EEXIST)
			return -errno;
		struct stat st;
		if (lstat(path, &st) || !S_ISDIR(st.st_mode))
			return -EINVAL;
		*p = '/';
	}
	if (dir) {
		if (!mkdir(path, 0755))
			return 0;
		if (errno != EEXIST)
			return -errno;
		struct stat st;
		return !lstat(path, &st) && S_ISDIR(st.st_mode) ? 0 : -EINVAL;
	}
	int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
	if (fd < 0)
		return -errno;
	int err = 0;
	for (;;) {
		char buf[8192];
		if (cancel && cancel(ctx)) {
			err = -ECANCELED;
			break;
		}
		ssize_t n = archive_read_data(a, buf, sizeof(buf));
		if (n == 0)
			break;
		if (n < 0) {
			err = -EIO;
			break;
		}
		if ((size_t)n > *left) {
			err = -EFBIG;
			break;
		}
		*left -= (size_t)n;
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(fd, buf + off, (size_t)(n - off));
			if (w <= 0) {
				err = w < 0 ? -errno : -EIO;
				break;
			}
			off += w;
		}
		if (err)
			break;
	}
	if (close(fd) && !err)
		err = -errno;
	if (err)
		unlink(path);
	return err;
}

/* A directory can follow its children in the archive. Restart with its prefix. */
enum {
	READ_SUBTREE = 1
};
static int process(struct archive *a, const char *path, const char *dest, int index, char *folder,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx) {
	size_t left = OUTPUT_LIMIT;
	struct archive_entry *e;
	int i = 0, status;
	char raw[256];
	bool created = false;
	while ((status = archive_read_next_header(a, &e)) == ARCHIVE_OK) {
		if (cancel && cancel(ctx))
			return -ECANCELED;
		if (i >= ENTRY_LIMIT)
			return -EFBIG;
		const char *name = archive_entry_pathname(e);
		if (archive_format(a) == ARCHIVE_FORMAT_RAW) {
			if (archive_filter_code(a, 0) == ARCHIVE_FILTER_NONE)
				return -EINVAL;
			const char *base = strrchr(path, '/');
			base = base ? base + 1 : path;
			if (strlen(base) >= sizeof(raw))
				return -ENAMETOOLONG;
			strcpy(raw, base);
			char *ext = strrchr(raw, '.');
			if (ext)
				*ext = 0;
			name = raw;
		}
		if (!name)
			return -EINVAL;
		while (!strncmp(name, "./", 2))
			name += 2;
		bool dir = archive_entry_filetype(e) == AE_IFDIR;
		if (dir && !*name)
			continue;
		if (!safe(name) || archive_entry_hardlink(e) || archive_entry_symlink(e) ||
		        (!dir && archive_entry_filetype(e) != AE_IFREG) || archive_entry_is_encrypted(e))
			return -EINVAL;
		if (!dest) {
			int r = visit(ctx, name,
			        dir                            ? -2
					: archive_entry_size_is_set(e) ? archive_entry_size(e)
					                               : -1);
			if (r)
				return r;
		} else if (i == index && dir && !*folder) {
			size_t n = strlen(name);
			if (n >= 256)
				return -ENAMETOOLONG;
			strcpy(folder, name);
			if (folder[n - 1] == '/')
				folder[n - 1] = 0;
			return READ_SUBTREE;
		} else if (index < 0 || i == index ||
		           (*folder && !strncmp(name, folder, strlen(folder)) &&
		                   name[strlen(folder)] == '/')) {
			if (!created) {
				if (mkdir(dest, 0755))
					return -errno;
				created = true;
			}
			int r = extract(a, dest, name, dir, &left, cancel, ctx);
			if (r == -EEXIST)
				return -EINVAL;
			if (r || (i == index && !*folder))
				return r;
		}
		i++;
	}
	return status == ARCHIVE_EOF && (!dest || created) ? 0 : -EINVAL;
}

static int read_archive(const char *path, const char *dest, int index, char *folder,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx) {
	if (!path || (!dest && !visit))
		return -EINVAL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	struct archive *a = archive_read_new();
	int r = -ENOMEM;
	if (a) {
		archive_read_support_format_zip(a);
		archive_read_support_format_tar(a);
		archive_read_support_format_rar(a);
		archive_read_support_format_rar5(a);
		archive_read_support_format_cpio(a);
		archive_read_support_format_raw(a);
		archive_read_support_filter_gzip(a);
		archive_read_support_filter_bzip2(a);
		archive_read_support_filter_zstd(a);
		archive_read_support_filter_compress(a);
		r = archive_read_open_fd(a, fd, 16384) == ARCHIVE_OK
		            ? process(a, path, dest, index, folder, visit, cancel, ctx)
		            : -EINVAL;
		archive_read_free(a);
	}
	close(fd);
	return r;
}

int archive_process(const char *path, const char *dest, int index,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx) {
	char folder[256] = {0};
	int r = read_archive(path, dest, index, folder, visit, cancel, ctx);
	if (r == READ_SUBTREE && *folder)
		return read_archive(path, dest, index, folder, visit, cancel, ctx);
	return r;
}
