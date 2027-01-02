/* SPDX-License-Identifier: MIT */
/* The file: "FWT1", the FNV-1a hash of what follows, then for each record its place, its id and its
   name, both with a NUL. */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fs.h>

#include "target_file.h"

#define HEAD     8
#define FILE_MAX (HEAD + FW89_PLACES * (1 + FW89_TARGET_ID_MAX + FW89_TARGET_NAME_MAX))
static const char magic[4] = {'F', 'W', 'T', '1'};

const char *fw89_target_is(const char *id, const char *prefix) {
	size_t n = strlen(prefix);
	return strncmp(id, prefix, n) ? NULL : id + n;
}

static uint32_t hash(const unsigned char *p, size_t n) {
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

/* A string of at most max bytes with its NUL at *p, or NULL. */
static const char *string(const unsigned char **p, const unsigned char *end, size_t max) {
	const char *s = (const char *)*p;
	size_t left = (size_t)(end - *p), n = strnlen(s, left < max ? left : max);
	if (n == left || n == max)
		return NULL;
	*p += n + 1;
	return s;
}

/* Calls each() when it isn't NULL. */
static int parse(const unsigned char *data, size_t len,
        void (*each)(const struct target_record *r, void *ctx), void *ctx) {
	uint32_t want;
	if (len < HEAD || memcmp(data, magic, sizeof(magic)))
		return -EBADMSG;
	memcpy(&want, data + 4, sizeof(want));
	if (want != hash(data + HEAD, len - HEAD))
		return -EBADMSG;
	const unsigned char *end = data + len;
	for (const unsigned char *p = data + HEAD; p < end;) {
		static struct target_record r;
		r.place = *p++;
		const char *id = string(&p, end, sizeof(r.target.id));
		const char *name = id ? string(&p, end, sizeof(r.target.name)) : NULL;
		if (!name)
			return -EBADMSG;
		if (each) {
			strcpy(r.target.id, id);
			strcpy(r.target.name, name);
			each(&r, ctx);
		}
	}
	return 0;
}

static int load(int fd, unsigned char **data, size_t *len) {
	struct stat st;
	if (fstat(fd, &st))
		return -errno;
	if (st.st_size < HEAD || st.st_size > FILE_MAX)
		return -EBADMSG;
	*len = (size_t)st.st_size;
	*data = malloc(*len);
	if (!*data)
		return -ENOMEM;
	size_t got = 0;
	while (got < *len) {
		ssize_t n = read(fd, *data + got, *len - got);
		if (n <= 0) {
			int err = n ? -errno : -EBADMSG;
			free(*data);
			return err;
		}
		got += (size_t)n;
	}
	return 0;
}

bool target_file_complete(const char *file, void *ctx) {
	unsigned char *data;
	size_t len;
	(void)ctx;
	int fd = open(file, O_RDONLY);
	if (fd < 0)
		return false;
	int err = load(fd, &data, &len);
	close(fd);
	if (err)
		return false;
	err = parse(data, len, NULL, NULL);
	free(data);
	return !err;
}

int target_file_read(const char *path, void (*each)(const struct target_record *r, void *ctx),
        void *ctx) {
	unsigned char *data;
	size_t len;
	int fd = fw89_file_open_legacy(path, target_file_complete, NULL);
	if (fd < 0)
		return fd;
	int err = load(fd, &data, &len);
	close(fd);
	if (err)
		return err;
	/* All or nothing. */
	err = parse(data, len, NULL, NULL);
	if (!err)
		err = parse(data, len, each, ctx);
	free(data);
	return err;
}

static void put(struct target_writer *w, const void *data, size_t len) {
	if (w->err)
		return;
	if (w->len + len > w->cap) {
		size_t cap = w->len + len + 512;
		unsigned char *more = realloc(w->data, cap);
		if (!more) {
			w->err = -ENOMEM;
			return;
		}
		w->data = more;
		w->cap = cap;
	}
	memcpy(w->data + w->len, data, len);
	w->len += len;
}

void target_file_add(struct target_writer *w, uint8_t place, const char *id, const char *name) {
	if (!w->len)
		put(w, (const char[HEAD]){0}, HEAD);
	put(w, &place, 1);
	put(w, id, strlen(id) + 1);
	put(w, name, strlen(name) + 1);
}

int target_file_commit(struct target_writer *w, const char *path) {
	if (!w->len)
		put(w, (const char[HEAD]){0}, HEAD);
	int err = w->err;
	if (!err) {
		uint32_t h = hash(w->data + HEAD, w->len - HEAD);
		memcpy(w->data, magic, sizeof(magic));
		memcpy(w->data + 4, &h, sizeof(h));
		err = fw89_file_replace(path, w->data, w->len);
	}
	free(w->data);
	*w = (struct target_writer){0};
	return err;
}
