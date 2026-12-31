/* SPDX-License-Identifier: MIT */
/*
 * File format (little endian):
 *   "FWST", u8 format (1), u8 0, u16 namespace version, u16 record count, u16 0,
 *   records: u16 key id, u8 type, u8 0, u16 length, data[length],
 *   u32 CRC-32 (IEEE) of everything before it.
 * Only values that differ from their defaults are stored, so a later firmware's new default
 * reaches every key the user never changed. Strings are stored without their NUL.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "safefile/safefile.h"
#include "settings/settings.h"
#include "text/text.h"

#define MAGIC       "FWST"
#define FORMAT      1
#define HEADER_SIZE 12
#define RECORD_HDR  6
#define FILE_MAX    (64 * 1024)
#define PATH_CAP    160

struct value {
	int32_t i;
	uint16_t len;
	uint8_t *buf;
};

struct store {
	struct store *next;
	unsigned refs;
	const struct settings_ns *ns;
	char dir[PATH_CAP], path[PATH_CAP], tmp[PATH_CAP];
	pthread_mutex_t lock;
	bool migrating;
	int unread; /* the file could not be read: this error, and it is left alone */
	struct settings_info info;
	struct value *v;
};

struct settings {
	struct store *st;
	struct bus *bus;
};

struct settings_old {
	const uint8_t *records;
	size_t size;
	unsigned count;
};

static pthread_mutex_t stores_lock = PTHREAD_MUTEX_INITIALIZER;
static struct store *stores;

static uint16_t get16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
	put16(p, (uint16_t)v);
	put16(p + 2, (uint16_t)(v >> 16));
}

static uint32_t crc32(const uint8_t *p, size_t n) {
	uint32_t c = 0xFFFFFFFFu;

	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
	}
	return ~c;
}

/* Table checks */

static bool valid_name(const char *s) {
	if (!s || !*s)
		return false;
	for (; *s; s++) {
		char c = *s;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		            c == '_' || c == '-'))
			return false;
	}
	return true;
}

static bool valid_key(const struct settings_key *k) {
	switch (k->type) {
		case SETTINGS_INT:
		case SETTINGS_BOOL:
			return k->min <= k->def && k->def <= k->max &&
			       (k->type == SETTINGS_INT || (k->min == 0 && k->max == 1));
		case SETTINGS_STR: {
			if (k->max < 1 || k->max > SETTINGS_VALUE_MAX)
				return false;
			const char *d = k->def_ptr ? k->def_ptr : "";
			size_t n = strnlen(d, (size_t)k->max);
			return n < (size_t)k->max && tx_utf8_valid(d, n);
		}
		case SETTINGS_BLOB:
			return k->max >= 1 && k->max <= SETTINGS_VALUE_MAX && k->def_len <= k->max &&
			       (k->def_len == 0 || k->def_ptr);
		default:
			return false;
	}
}

static bool valid_ns(const struct settings_ns *ns) {
	if (!ns || !valid_name(ns->name) || (ns->n_keys && !ns->keys))
		return false;
	for (size_t i = 0; i < ns->n_keys; i++) {
		if (ns->keys[i].id == SETTINGS_KEY_ALL || !valid_key(&ns->keys[i]))
			return false;
		for (size_t j = 0; j < i; j++) {
			if (ns->keys[j].id == ns->keys[i].id)
				return false;
		}
	}
	return true;
}

/* Values */

static int find(const struct store *st, uint16_t id) {
	for (size_t i = 0; i < st->ns->n_keys; i++) {
		if (st->ns->keys[i].id == id)
			return (int)i;
	}
	return -1;
}

static void set_default(struct store *st, size_t i) {
	const struct settings_key *k = &st->ns->keys[i];
	struct value *v = &st->v[i];

	v->i = k->def;
	v->len = 0;
	if (k->type == SETTINGS_STR) {
		v->len = k->def_ptr ? (uint16_t)strlen(k->def_ptr) : 0;
		memcpy(v->buf, k->def_ptr ? k->def_ptr : "", v->len + 1u);
	} else if (k->type == SETTINGS_BLOB) {
		v->len = k->def_len;
		if (v->len)
			memcpy(v->buf, k->def_ptr, v->len);
	}
}

static void set_defaults(struct store *st) {
	for (size_t i = 0; i < st->ns->n_keys; i++)
		set_default(st, i);
}

static bool is_default(const struct store *st, size_t i) {
	const struct settings_key *k = &st->ns->keys[i];
	const struct value *v = &st->v[i];

	switch (k->type) {
		case SETTINGS_INT:
		case SETTINGS_BOOL:
			return v->i == k->def;
		case SETTINGS_STR:
			return strcmp((const char *)v->buf, k->def_ptr ? k->def_ptr : "") == 0;
		default:
			return v->len == k->def_len && (v->len == 0 || !memcmp(v->buf, k->def_ptr, v->len));
	}
}

/* Checks a value for key k; data/len for strings (without NUL) and blobs. */
static int check_value(const struct settings_key *k, int32_t i, const void *data, size_t len) {
	switch (k->type) {
		case SETTINGS_INT:
		case SETTINGS_BOOL:
			return i < k->min || i > k->max ? -ERANGE : 0;
		case SETTINGS_STR:
			if (len + 1 > (size_t)k->max)
				return -E2BIG;
			if (memchr(data, '\0', len) || !tx_utf8_valid(data, len))
				return -EILSEQ;
			return 0;
		default:
			return len > (size_t)k->max ? -E2BIG : 0;
	}
}

/* Stores a checked value; returns whether it changed. */
static bool assign(struct store *st, size_t idx, int32_t i, const void *data, size_t len) {
	const struct settings_key *k = &st->ns->keys[idx];
	struct value *v = &st->v[idx];

	if (k->type == SETTINGS_INT || k->type == SETTINGS_BOOL) {
		bool changed = v->i != i;
		v->i = i;
		return changed;
	}
	if (v->len == len && (len == 0 || !memcmp(v->buf, data, len)))
		return false;
	if (len)
		memcpy(v->buf, data, len);
	v->len = (uint16_t)len;
	if (k->type == SETTINGS_STR)
		v->buf[len] = '\0';
	return true;
}

/* Files */

static size_t file_cap(const struct settings_ns *ns) {
	return HEADER_SIZE + ns->n_keys * (RECORD_HDR + SETTINGS_VALUE_MAX) + 4;
}

static size_t serialize(const struct store *st, uint8_t *buf) {
	size_t pos = HEADER_SIZE;
	uint16_t count = 0;

	memcpy(buf, MAGIC, 4);
	buf[4] = FORMAT;
	buf[5] = 0;
	put16(buf + 6, st->ns->version);
	for (size_t i = 0; i < st->ns->n_keys; i++) {
		const struct settings_key *k = &st->ns->keys[i];
		const struct value *v = &st->v[i];
		uint16_t len;
		if (is_default(st, i))
			continue;
		put16(buf + pos, k->id);
		buf[pos + 2] = k->type;
		buf[pos + 3] = 0;
		if (k->type == SETTINGS_INT) {
			len = 4;
			put32(buf + pos + RECORD_HDR, (uint32_t)v->i);
		} else if (k->type == SETTINGS_BOOL) {
			len = 1;
			buf[pos + RECORD_HDR] = (uint8_t)v->i;
		} else {
			len = v->len;
			memcpy(buf + pos + RECORD_HDR, v->buf, len);
		}
		put16(buf + pos + 4, len);
		pos += RECORD_HDR + len;
		count++;
	}
	put16(buf + 8, count);
	put16(buf + 10, 0);
	put32(buf + pos, crc32(buf, pos));
	return pos + 4;
}

static int save(struct store *st) {
	if (st->unread)
		return st->unread;
	uint8_t *buf = malloc(file_cap(st->ns));

	if (!buf)
		return -ENOMEM;
	int r = safefile_replace(st->path, buf, serialize(st, buf));
	free(buf);
	return r;
}

/* Reads the file; -ENOENT without one. */
static int read_file(const char *path, uint8_t **out, size_t *size) {
	int fd = open(path, O_RDONLY);
	size_t n = 0, cap = 512;
	uint8_t *buf;

	if (fd < 0)
		return -errno;
	buf = malloc(cap);
	for (;;) {
		if (!buf) {
			close(fd);
			return -ENOMEM;
		}
		ssize_t r = read(fd, buf + n, cap - n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			r = -errno;
			free(buf);
			close(fd);
			return (int)r;
		}
		if (r == 0)
			break;
		n += (size_t)r;
		if (n == cap) {
			if (cap >= FILE_MAX) {
				free(buf);
				close(fd);
				return -EFBIG;
			}
			uint8_t *grown = realloc(buf, cap * 2);
			if (!grown)
				free(buf);
			buf = grown;
			cap *= 2;
		}
	}
	close(fd);
	*out = buf;
	*size = n;
	return 0;
}

/* Checks the header, the records' bounds and the CRC. */
static bool parse(const uint8_t *buf, size_t n, uint16_t *version, struct settings_old *old) {
	if (n < HEADER_SIZE + 4 || memcmp(buf, MAGIC, 4) || buf[4] != FORMAT)
		return false;
	if (crc32(buf, n - 4) != get32(buf + n - 4))
		return false;
	unsigned count = get16(buf + 8);
	size_t pos = HEADER_SIZE, end = n - 4;
	for (unsigned i = 0; i < count; i++) {
		if (pos + RECORD_HDR > end)
			return false;
		pos += RECORD_HDR + get16(buf + pos + 4);
		if (pos > end)
			return false;
	}
	if (pos != end)
		return false;
	*version = get16(buf + 6);
	old->records = buf + HEADER_SIZE;
	old->size = end - HEADER_SIZE;
	old->count = count;
	return true;
}

bool settings_old_get(const struct settings_old *old, uint16_t id, uint8_t *type, const void **data,
        size_t *len) {
	const uint8_t *p = old->records;

	for (unsigned i = 0; i < old->count; i++) {
		uint16_t n = get16(p + 4);
		if (get16(p) == id) {
			*type = p[2];
			*data = p + RECORD_HDR;
			*len = n;
			return true;
		}
		p += RECORD_HDR + n;
	}
	return false;
}

bool settings_old_int(const struct settings_old *old, uint16_t id, int32_t *value) {
	const void *data;
	uint8_t type;
	size_t len;

	if (!settings_old_get(old, id, &type, &data, &len))
		return false;
	if (type == SETTINGS_INT && len == 4)
		*value = (int32_t)get32(data);
	else if (type == SETTINGS_BOOL && len == 1)
		*value = *(const uint8_t *)data;
	else
		return false;
	return true;
}

/* Takes the records whose id and type match a key and whose value is valid for it. */
static void apply(struct store *st, const struct settings_old *old) {
	for (size_t i = 0; i < st->ns->n_keys; i++) {
		const struct settings_key *k = &st->ns->keys[i];
		const void *data;
		uint8_t type;
		size_t len;
		int32_t iv = 0;

		if (!settings_old_get(old, k->id, &type, &data, &len) || type != k->type)
			continue;
		if (type == SETTINGS_INT || type == SETTINGS_BOOL) {
			if (!settings_old_int(old, k->id, &iv))
				continue;
		}
		if (check_value(k, iv, data, len) == 0)
			assign(st, i, iv, data, len);
	}
}

static bool tmp_valid(const char *tmp, void *ctx) {
	(void)tmp;
	return *(const bool *)ctx;
}

/* A <file>.tmp without its file is taken when it is whole (header, records, CRC). One that can't
   be read now stays: it may be the only copy. */
static int recover(const struct store *st) {
	struct settings_old old;
	struct stat sb;
	uint16_t version;
	uint8_t *buf = NULL;
	size_t n = 0;
	bool whole = false;

	if (stat(st->path, &sb) < 0 && errno == ENOENT) {
		int r = read_file(st->tmp, &buf, &n);
		if (r < 0 && r != -EFBIG)
			return r;
		whole = r == 0 && parse(buf, n, &version, &old);
		free(buf);
	}
	return safefile_recover(st->path, tmp_valid, &whole);
}

static void load(struct store *st, struct settings *h) {
	struct settings_old old;
	uint16_t version;
	uint8_t *buf = NULL;
	size_t n = 0;

	set_defaults(st);
	int r = recover(st);
	if (r >= 0)
		r = read_file(st->path, &buf, &n);
	if (r == -ENOENT)
		return;
	if (r < 0 && r != -EFBIG)
		st->unread = r;
	if (r < 0 || !parse(buf, n, &version, &old)) {
		st->info.damaged = true;
		free(buf);
		return;
	}
	st->info.from_file = true;
	st->info.file_version = version;
	apply(st, &old);
	if (version < st->ns->version) {
		st->migrating = true;
		if (st->ns->migrate && st->ns->migrate(h, version, &old) < 0)
			set_defaults(st);
		st->migrating = false;
		st->info.migrated = true;
		save(st);
	}
	free(buf);
}

static int make_paths(struct store *st, const char *dir) {
	size_t dl = strlen(dir), nl = strlen(st->ns->name);

	if (dl == 0 || dl + 1 + nl + 5 > PATH_CAP)
		return -ENAMETOOLONG;
	memcpy(st->dir, dir, dl + 1);
	memcpy(st->path, dir, dl);
	st->path[dl] = '/';
	memcpy(st->path + dl + 1, st->ns->name, nl + 1);
	memcpy(st->tmp, st->path, dl + 1 + nl);
	memcpy(st->tmp + dl + 1 + nl, ".tmp", 5);
	return 0;
}

static struct store *store_new(const struct settings_ns *ns, const char *dir) {
	size_t arena = 0, n = ns->n_keys;

	for (size_t i = 0; i < n; i++) {
		if (ns->keys[i].type == SETTINGS_STR || ns->keys[i].type == SETTINGS_BLOB)
			arena += (size_t)ns->keys[i].max;
	}
	struct store *st = calloc(1, sizeof(*st) + n * sizeof(struct value) + arena);
	if (!st)
		return NULL;
	st->ns = ns;
	st->v = (struct value *)(st + 1);
	uint8_t *p = (uint8_t *)(st->v + n);
	for (size_t i = 0; i < n; i++) {
		if (ns->keys[i].type == SETTINGS_STR || ns->keys[i].type == SETTINGS_BLOB) {
			st->v[i].buf = p;
			p += ns->keys[i].max;
		}
	}
	int r = make_paths(st, dir);
	if (r < 0) {
		free(st);
		errno = -r;
		return NULL;
	}
	pthread_mutex_init(&st->lock, NULL);
	return st;
}

struct settings *settings_open(const struct settings_ns *ns, const char *dir, struct bus *bus) {
	struct settings *h;
	struct store *st;

	if (!valid_ns(ns) || !dir) {
		errno = EINVAL;
		return NULL;
	}
	h = calloc(1, sizeof(*h));
	if (!h)
		return NULL;
	h->bus = bus;

	pthread_mutex_lock(&stores_lock);
	for (st = stores; st; st = st->next) {
		if (st->ns == ns && !strcmp(st->dir, dir))
			break;
	}
	if (!st) {
		st = store_new(ns, dir);
		if (!st) {
			pthread_mutex_unlock(&stores_lock);
			free(h);
			return NULL;
		}
		safefile_mkdirs(dir); /* a failure shows when a value is saved */
		h->st = st;
		load(st, h);
		st->next = stores;
		stores = st;
	}
	st->refs++;
	h->st = st;
	pthread_mutex_unlock(&stores_lock);
	return h;
}

void settings_close(struct settings *h) {
	if (!h)
		return;
	pthread_mutex_lock(&stores_lock);
	struct store *st = h->st;
	if (--st->refs == 0) {
		for (struct store **pp = &stores; *pp; pp = &(*pp)->next) {
			if (*pp == st) {
				*pp = st->next;
				break;
			}
		}
		pthread_mutex_destroy(&st->lock);
		free(st);
	}
	pthread_mutex_unlock(&stores_lock);
	free(h);
}

static void publish(struct settings *h, uint16_t key) {
	struct settings_changed c = {h->st->ns->id, key};

	if (h->bus)
		bus_publish(h->bus, BUS_TOPIC_SETTINGS, SETTINGS_EVT_CHANGED, &c, sizeof(c));
}

static int set_value(
        struct settings *h, uint16_t key, uint8_t type, int32_t i, const void *data, size_t len) {
	struct store *st = h->st;
	uint8_t saved[SETTINGS_VALUE_MAX];
	struct value before;
	int r;

	pthread_mutex_lock(&st->lock);
	int idx = find(st, key);
	if (idx < 0) {
		r = -ENOENT;
		goto out;
	}
	const struct settings_key *k = &st->ns->keys[idx];
	if (k->type != type) {
		r = -EINVAL;
		goto out;
	}
	r = check_value(k, i, data, len);
	if (r < 0)
		goto out;
	before = st->v[idx];
	if (before.buf)
		memcpy(saved, before.buf, before.len);
	if (!assign(st, (size_t)idx, i, data, len))
		goto out;
	if (!st->migrating) {
		r = save(st);
		/* A read-only /data (a RAM boot on a damaged FFS) never takes a save: the value holds
		 * until the next start instead of being refused. */
		if (r == -EROFS)
			r = 1;
		if (r < 0) {
			assign(st, (size_t)idx, before.i, saved, before.len);
			goto out;
		}
		r = 1;
	}
out:
	pthread_mutex_unlock(&st->lock);
	if (r == 1) {
		publish(h, key);
		r = 0;
	}
	return r;
}

int settings_set_int(struct settings *s, uint16_t key, int32_t value) {
	return set_value(s, key, SETTINGS_INT, value, NULL, 0);
}

int settings_set_bool(struct settings *s, uint16_t key, bool value) {
	return set_value(s, key, SETTINGS_BOOL, value, NULL, 0);
}

int settings_set_str(struct settings *s, uint16_t key, const char *value) {
	size_t n = strnlen(value, SETTINGS_VALUE_MAX);
	return set_value(s, key, SETTINGS_STR, 0, value, n);
}

int settings_set_blob(struct settings *s, uint16_t key, const void *data, size_t len) {
	return set_value(s, key, SETTINGS_BLOB, 0, data, len);
}

static const struct value *get(struct store *st, uint16_t key, uint8_t type) {
	int idx = find(st, key);
	return idx >= 0 && st->ns->keys[idx].type == type ? &st->v[idx] : NULL;
}

int32_t settings_get_int(struct settings *s, uint16_t key) {
	pthread_mutex_lock(&s->st->lock);
	const struct value *v = get(s->st, key, SETTINGS_INT);
	int32_t r = v ? v->i : 0;
	pthread_mutex_unlock(&s->st->lock);
	return r;
}

bool settings_get_bool(struct settings *s, uint16_t key) {
	pthread_mutex_lock(&s->st->lock);
	const struct value *v = get(s->st, key, SETTINGS_BOOL);
	bool r = v && v->i;
	pthread_mutex_unlock(&s->st->lock);
	return r;
}

size_t settings_get_str(struct settings *s, uint16_t key, char *buf, size_t cap) {
	size_t n = 0;

	pthread_mutex_lock(&s->st->lock);
	const struct value *v = get(s->st, key, SETTINGS_STR);
	if (v)
		n = tx_utf8_copy(buf, cap, (const char *)v->buf);
	else if (cap)
		buf[0] = '\0';
	pthread_mutex_unlock(&s->st->lock);
	return n;
}

size_t settings_get_blob(struct settings *s, uint16_t key, void *buf, size_t cap) {
	size_t n = 0;

	pthread_mutex_lock(&s->st->lock);
	const struct value *v = get(s->st, key, SETTINGS_BLOB);
	if (v) {
		n = v->len;
		memcpy(buf, v->buf, n < cap ? n : cap);
	}
	pthread_mutex_unlock(&s->st->lock);
	return n;
}

int settings_reset(struct settings *s) {
	struct store *st = s->st;
	int r = 0;

	pthread_mutex_lock(&st->lock);
	unlink(st->tmp);
	if (unlink(st->path) < 0 && errno != ENOENT)
		r = -errno;
	else {
		set_defaults(st);
		st->unread = 0;
	}
	pthread_mutex_unlock(&st->lock);
	if (r == 0)
		publish(s, SETTINGS_KEY_ALL);
	return r;
}

void settings_get_info(struct settings *s, struct settings_info *out) {
	pthread_mutex_lock(&s->st->lock);
	*out = s->st->info;
	pthread_mutex_unlock(&s->st->lock);
}

int settings_read_string(struct settings *s, uint16_t key, char *buf, size_t cap) {
	if (!s || !buf || !cap)
		return -EINVAL;
	pthread_mutex_lock(&s->st->lock);
	const struct value *v = get(s->st, key, SETTINGS_STR);
	int result = 0;
	if (!v)
		result = find(s->st, key) < 0 ? -ENOENT : -EINVAL;
	else if (strlen((const char *)v->buf) >= cap)
		result = -ENOSPC;
	if (result)
		buf[0] = 0;
	else
		strcpy(buf, (const char *)v->buf);
	pthread_mutex_unlock(&s->st->lock);
	return result;
}
