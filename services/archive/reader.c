/* SPDX-License-Identifier: MIT */
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <text/text.h>
#include "reader.h"

#define INPUT_BLOCK  16384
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

/* A name in another encoding is taken for CP866, what DOS and Windows archivers write for Russian
 * names (its box drawing is CP437's too). OUT holds 3 bytes for each of the name's. */
static void from_cp866(const char *name, char *out) {
	static const uint16_t box[48] = {0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
	        0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510, 0x2514, 0x2534, 0x252c,
	        0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
	        0x256c, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a,
	        0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580};
	static const uint16_t last[16] = {0x401, 0x451, 0x404, 0x454, 0x407, 0x457, 0x40e, 0x45e, 0xb0,
	        0x2219, 0xb7, 0x221a, 0x2116, 0xa4, 0x25a0, 0xa0};
	for (; *name; name++) {
		unsigned c = (unsigned char)*name;
		if (c >= 0xf0)
			c = last[c - 0xf0];
		else if (c >= 0xe0)
			c += 0x440 - 0xe0;
		else if (c >= 0xb0)
			c = box[c - 0xb0];
		else if (c >= 0x80)
			c += 0x410 - 0x80;
		out += tx_utf8_encode(c, out);
	}
	*out = 0;
}

/* PATH is a folder of ours; its buffer holds PATH_ROOM bytes. */
#define PATH_ROOM 512
static void remove_tree(char *path) {
	size_t n = strlen(path);
	for (;;) {
		/* From the start after each removal: a folder that changes is not read on. */
		DIR *d = opendir(path);
		struct dirent *e = NULL;
		while (d && (e = readdir(d)) && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")))
			;
		bool fits = e && snprintf(path + n, PATH_ROOM - n, "/%s", e->d_name) < (int)(PATH_ROOM - n);
		if (d)
			closedir(d);
		if (!fits)
			break;
		struct stat st;
		if (!lstat(path, &st) && S_ISDIR(st.st_mode))
			remove_tree(path);
		else
			unlink(path);
		bool gone = lstat(path, &st) != 0;
		path[n] = 0;
		if (!gone)
			return;
	}
	path[n] = 0;
	rmdir(path);
}

/* Why libarchive has no more data: input_read()'s error, or damage. */
static int unreadable(struct archive *a) {
	int err = archive_errno(a);
	return err == EIO || err == ENODEV ? -err : -EBADMSG;
}

static int extract(struct archive *a, const char *dest, const char *name, bool dir, size_t *left,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx) {
	char path[PATH_ROOM];
	if (snprintf(path, sizeof(path), "%s/%s", dest, name) >= (int)sizeof(path))
		return -ENAMETOOLONG;
	if (dir && path[strlen(path) - 1] == '/')
		path[strlen(path) - 1] = 0;
	/* What safe() lets through but the card's FAT refuses. */
	if (!strncmp(dest, "/card/", 6))
		for (char *p = path + strlen(dest); (p = strpbrk(p, "*?\"<>|")); p++)
			*p = '_';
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
	int64_t written = 0;
	int err = visit ? visit(ctx, name, dir ? -2 : 0) : 0;
	if (err)
		return err;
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
			err = unreadable(a);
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
		written += off;
		if (!err && visit)
			err = visit(ctx, name, written);
		if (err)
			break;
	}
	if (close(fd) && !err)
		err = -errno;
	if (err)
		unlink(path);
	return err;
}

/* The checksum of a compressed archive comes after its last entry, where the format has stopped
 * reading. */
static int verify(struct archive *a) {
	int filter = archive_filter_code(a, 0);
	bool sum = filter == ARCHIVE_FILTER_GZIP || filter == ARCHIVE_FILTER_BZIP2 ||
	           filter == ARCHIVE_FILTER_ZSTD;
	return sum && archive_read_to_end(a) != ARCHIVE_OK ? unreadable(a) : 0;
}

/* What was extracted, over every time the archive was opened for it. */
struct output {
	bool created;
	unsigned files;
	size_t left;
	int from; /* the first entry not seen yet */
	bool damaged;
};

enum {
	READ_SUBTREE = 1, /* a directory can follow its children in the archive: restart with its prefix */
	READ_ON           /* libarchive can't go on after this damage: open the archive again */
};

/* Whether an entry can be read without those before it. */
static bool separate(struct archive *a) {
	int format = archive_format(a) & ARCHIVE_FORMAT_BASE_MASK;
	return format == ARCHIVE_FORMAT_ZIP || format == ARCHIVE_FORMAT_RAR ||
	       format == ARCHIVE_FORMAT_RAR_V5;
}

static int process(struct archive *a, const char *path, const char *dest, int index, char *folder,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx,
        struct output *out) {
	struct archive_entry *e;
	int i = 0, status;
	char raw[256], converted[3 * 255 + 1];
	/* A warning is about the entry, a name that can't be converted for example: it is usable. */
	while ((status = archive_read_next_header(a, &e)) == ARCHIVE_OK || status == ARCHIVE_WARN) {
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
		if (!name) { /* the archive says UTF-8 and it isn't: libarchive keeps the bytes to itself */
			snprintf(raw, sizeof(raw), "file-%d", i + 1);
			name = raw;
		}
		size_t name_len = strlen(name);
		if (!tx_utf8_valid(name, name_len)) {
			if (name_len > 255)
				return -ENAMETOOLONG;
			from_cp866(name, converted);
			name = converted;
		}
		while (!strncmp(name, "./", 2))
			name += 2;
		bool dir = archive_entry_filetype(e) == AE_IFDIR;
		if (dir && !*name)
			continue;
		if (i < out->from) {
			i++;
			continue;
		}
		if (!safe(name) || archive_entry_hardlink(e) || archive_entry_symlink(e) ||
		        (!dir && archive_entry_filetype(e) != AE_IFREG))
			return -EINVAL;
		if (archive_entry_is_encrypted(e))
			return -ENOTSUP;
		int r = 0;
		if (!dest) {
			r = visit(ctx, name,
			        dir                            ? -2
			        : archive_entry_size_is_set(e) ? archive_entry_size(e)
			                                       : -1);
			if (r)
				return r;
		} else if (index == -2) {
			int take = visit ? visit(ctx, name, -3) : -EINVAL;
			if (take < 0)
				return take;
			if (take) {
				if (!out->created) {
					if (mkdir(dest, 0755))
						return -errno;
					out->created = true;
				}
				r = extract(a, dest, name, dir, &out->left, visit, cancel, ctx);
				if (r && r != -EBADMSG)
					return r == -EEXIST ? -EINVAL : r;
				out->files += !dir && !r;
			}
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
			if (!out->created) {
				if (mkdir(dest, 0755))
					return -errno;
				out->created = true;
			}
			r = extract(a, dest, name, dir, &out->left, visit, cancel, ctx);
			if (r == -EEXIST)
				return -EINVAL;
			if (r && r != -EBADMSG)
				return r;
			out->files += !dir && !r;
			if (i == index && !*folder && !r)
				return verify(a);
		}
		i++;
		if (r) {
			out->damaged = true;
			out->from = i;
			r = visit ? visit(ctx, name, -4) : 0;
			return r ? r : separate(a) ? READ_ON : -EBADMSG;
		}
	}
	if (status != ARCHIVE_EOF && archive_read_has_encrypted_entries(a) == 1)
		return -ENOTSUP;
	if (out->damaged)
		return -EBADMSG;
	if (status != ARCHIVE_EOF || (dest && !out->created))
		return -EINVAL;
	return dest ? verify(a) : 0;
}

/* The archive's file. Its reads fail once cancelled: libarchive unpacks a whole entry of a
 * compressed TAR to skip it, without asking. */
struct input {
	int fd;
	int64_t size;
	bool (*cancel)(void *);
	void *ctx;
	char block[INPUT_BLOCK];
};

static ssize_t input_read(struct archive *a, void *ctx, const void **block) {
	struct input *in = ctx;
	if (in->cancel && in->cancel(in->ctx)) {
		archive_set_error(a, ECANCELED, "cancelled");
		return -1;
	}
	ssize_t n;
	do
		n = read(in->fd, in->block, sizeof(in->block));
	while (n < 0 && errno == EINTR);
	if (n < 0)
		archive_set_error(a, errno, "read");
	*block = in->block;
	return n;
}

/* Bytes skipped; the rest of the request is read. */
static int64_t input_skip(struct archive *a, void *ctx, int64_t request) {
	(void)a;
	struct input *in = ctx;
	off_t at = lseek(in->fd, 0, SEEK_CUR);
	if (at < 0 || request <= 0 || request > in->size - at)
		return 0;
	return lseek(in->fd, (off_t)request, SEEK_CUR) < 0 ? 0 : request;
}

static int64_t input_seek(struct archive *a, void *ctx, int64_t request, int whence) {
	struct input *in = ctx;
	off_t to = (off_t)request;
	off_t at = to == request ? lseek(in->fd, to, whence) : -1;
	if (at >= 0)
		return at;
	archive_set_error(a, EINVAL, "seek");
	return ARCHIVE_FATAL;
}

static int open_input(struct archive *a, struct input *in) {
	archive_read_set_read_callback(a, input_read);
	archive_read_set_skip_callback(a, input_skip);
	archive_read_set_seek_callback(a, input_seek);
	archive_read_set_callback_data(a, in);
	return archive_read_open1(a);
}

static int read_once(const char *path, const char *dest, int index, char *folder,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx,
        struct output *out) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	struct stat st;
	struct archive *a = archive_read_new();
	struct input *in = malloc(sizeof(*in));
	int r = -ENOMEM;
	if (a && in && fstat(fd, &st)) {
		r = -errno;
	} else if (a && in) {
		in->fd = fd;
		in->size = st.st_size;
		in->cancel = cancel;
		in->ctx = ctx;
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
		r = open_input(a, in) == ARCHIVE_OK
		            ? process(a, path, dest, index, folder, visit, cancel, ctx, out)
		            : -EINVAL;
		if (r < 0 && cancel && cancel(ctx))
			r = -ECANCELED;
	}
	archive_read_free(a);
	free(in);
	close(fd);
	return r;
}

static int read_archive(const char *path, const char *dest, int index, char *folder,
        int (*visit)(void *, const char *, int64_t), bool (*cancel)(void *), void *ctx) {
	if (!path || (!dest && !visit))
		return -EINVAL;
	struct output out = {.left = OUTPUT_LIMIT};
	int r;
	do
		r = read_once(path, dest, index, folder, visit, cancel, ctx, &out);
	while (r == READ_ON);
	char made[PATH_ROOM];
	if (r < 0 && out.created && (r == -ECANCELED || !out.files) &&
	        snprintf(made, sizeof(made), "%s", dest) < (int)sizeof(made))
		remove_tree(made);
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
