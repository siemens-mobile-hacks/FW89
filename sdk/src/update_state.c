/* SPDX-License-Identifier: MIT */
/* Only an approved manifest can resume. Its cached copy is disposable.
 * A missing preferences file means that the user wants all defaults. */
#if defined(__NuttX__) || defined(FW89_RELEASE_TEST)
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include <sys/stat.h>
#include <safefile/safefile.h>
#include <fw89/fs.h>
#include "miniz.h"
#include "release.h"

#ifdef FW89_RELEASE_TEST
#define DIR_UPDATES "updates"
#else
#define DIR_UPDATES FW89_FOLDER_SYSTEM "/updates"
#endif
#define PENDING DIR_UPDATES "/pending"
#define CACHE   DIR_UPDATES "/release.json"
#define OMITTED DIR_UPDATES "/omitted"

struct consent {
	char digest[65], channel[8];
	uint8_t mode, storage;
	struct deferred_record defer[APPSTORE_MAX];
};

struct record {
	uint32_t crc;
	union {
		struct consent consent;
		char omitted[sizeof(((struct release_state *)0)->omitted)];
	} data;
};

static int read_record(int fd, struct record *file) {
	ssize_t n = read(fd, file, sizeof(*file));
	char extra;
	if (n < 0)
		return -errno;
	if (n <= 4 || read(fd, &extra, 1) != 0 ||
	        file->crc != mz_crc32(0, (unsigned char *)&file->data, (size_t)n - 4))
		return -EBADMSG;
	return (int)n - 4;
}
/* A damaged record would stop every later update. */
static int drop(const char *path) {
	syslog(LOG_WARNING, "store: %s is damaged, deleted\n", path);
	return unlink(path) ? -errno : 0;
}
static bool valid(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	int n = read_record(fd, ctx);
	close(fd);
	return n > 0;
}
static int load(const char *path, struct record *file) {
	int fd = safefile_open(path, valid, file);
	if (fd < 0)
		return fd == -ENOENT ? 0 : fd;
	int n = read_record(fd, file);
	close(fd);
	return n == -EBADMSG ? drop(path) : n;
}
static int save(const char *path, struct record *file, size_t n, bool probe) {
	int ret = safefile_mkdirs(DIR_UPDATES);
	if (ret)
		return ret;
	file->crc = (uint32_t)mz_crc32(0, (unsigned char *)&file->data, n);
	if (!probe)
		return safefile_replace(path, file, n + 4);
	struct safefile f;
	ret = safefile_begin(&f, DIR_UPDATES "/probe");
	if (!ret) {
		ret = safefile_write(&f, file, n + 4);
		if (!ret && fsync(f.fd))
			ret = -errno;
		safefile_abort(&f);
	}
	return ret;
}
static int preferences(struct record *file) {
	int n = load(OMITTED, file);
	if (n < 0)
		return n;
	char *p = file->data.omitted;
	if (!n) {
		*p = 0;
		return 0;
	}
	bool good = !p[n - 1];
	for (int i = 0; good && i < n - 1;) {
		size_t len = strlen(p + i);
		good = len && len <= APPSTORE_NAME_MAX && i + (int)len < n - 1;
		i += (int)len + 1;
	}
	if (good)
		return n - 1;
	*p = 0;
	return drop(OMITTED);
}
int sdk_preference(const char *bundle, bool omit) {
	struct record *file = malloc(sizeof(*file));
	if (!file)
		return -ENOMEM;
	int n = preferences(file), ret = n < 0 ? n : 0;
	char *p = file->data.omitted;
	if (!ret) {
		int i = 0;
		while (i < n && strcmp(p + i, bundle))
			i += (int)strlen(p + i) + 1;
		int len = (int)strlen(bundle) + 1;
		if (omit && i == n) {
			if (len < 2 || len > APPSTORE_NAME_MAX + 1 ||
			        n + len >= (int)sizeof(file->data.omitted))
				ret = -ENOSPC;
			else {
				memcpy(p + n, bundle, (size_t)len);
				p[n + len] = 0;
				ret = save(OMITTED, file, (size_t)(n + len + 1), false);
			}
		} else if (!omit && i < n) {
			memmove(p + i, p + i + len, (size_t)(n - i - len + 1));
			ret = save(OMITTED, file, (size_t)(n - len + 1), false);
		}
	}
	free(file);
	return ret;
}
int sdk_state_load(struct release_state *state) {
	struct record *file = malloc(sizeof(*file));
	if (!file)
		return -ENOMEM;
	memset(state, 0, sizeof(*state));
	int n = load(PENDING, file);
	if (n > 0) {
		const struct consent *c = &file->data.consent;
		if (n != sizeof(*c) || c->storage > CARD_DISK || c->digest[64] ||
		        strspn(c->digest, "0123456789abcdef") != 64 || c->channel[7] ||
		        (strcmp(c->channel, "stable") && strcmp(c->channel, "testing")) ||
		        (c->mode != RELEASE_SYSTEM && c->mode != RELEASE_APPS))
			n = drop(PENDING);
		else {
			strcpy(state->pending, c->digest);
			strcpy(state->channel, c->channel);
			state->mode = c->mode;
			state->storage = c->storage;
			memcpy(state->defer, c->defer, sizeof(c->defer));
		}
	}
	if (n >= 0)
		n = preferences(file);
	if (n >= 0)
		memcpy(state->omitted, file->data.omitted, (size_t)n + 1);
	free(file);
	return n < 0 ? n : 0;
}
/* A full drive is not a full apps area. */
static int disk_full(int ret) {
	return ret == -ENOSPC ? -EDQUOT : ret;
}
int sdk_state_approval(char digest[65], char channel[8], unsigned *mode) {
	struct release_state *state = malloc(sizeof(*state));
	int ret = state ? sdk_state_load(state) : -ENOMEM;
	if (!ret && state->pending[0]) {
		memcpy(digest, state->pending, 65);
		memcpy(channel, state->channel, 8);
		*mode = state->mode;
		ret = state->storage ? 2 : 1;
	}
	free(state);
	return ret;
}
size_t sdk_consent_size(void) {
	return sizeof(struct consent) + sizeof(uint32_t);
}

void sdk_clear_manifest(void) {
	unlink(CACHE);
	unlink(CACHE ".tmp");
}

int sdk_pending(const struct release *r, bool probe) {
	if (!r) {
		if (unlink(PENDING ".tmp") && errno != ENOENT)
			return -errno;
		if (unlink(PENDING) && errno != ENOENT)
			return -errno;
		sdk_clear_manifest();
		return 0;
	}
	struct record *file = calloc(1, sizeof(*file));
	if (!file)
		return -ENOMEM;
	struct consent *c = &file->data.consent;
	strcpy(c->digest, r->digest);
	strcpy(c->channel, r->channel);
	c->mode = (uint8_t)r->mode;
	c->storage = (uint8_t)r->storage;
	memcpy(c->defer, r->state.defer, sizeof(c->defer));
	int ret = save(PENDING, file, sizeof(*c), probe);
	free(file);
	return disk_full(ret);
}

int sdk_cache_manifest(const struct fw89_release *u) {
	int ret = safefile_mkdirs(DIR_UPDATES);
	return disk_full(ret ? ret : safefile_replace(CACHE, u->original, u->len));
}

int sdk_cached_body(char **body, size_t *len) {
	struct stat st;
	if (stat(CACHE, &st) || st.st_size <= 0 || st.st_size > 65536)
		return -ENOENT;
	size_t n = (size_t)st.st_size;
	char *buf = malloc(n + 1);
	if (!buf)
		return -ENOMEM;
	int fd = open(CACHE, O_RDONLY);
	ssize_t got = fd < 0 ? -1 : read(fd, buf, n + 1);
	if (fd >= 0)
		close(fd);
	if (got != (ssize_t)n) {
		free(buf);
		return -EIO;
	}
	buf[n] = 0;
	*body = buf;
	*len = n;
	return 0;
}

bool sdk_deferred(const struct appstore *s, bool *skip) {
	struct release_state *state = malloc(sizeof(*state));
	bool any = false;
	if (state && !sdk_state_load(state) && state->pending[0]) {
		for (unsigned i = 0; i < s->n; i++) {
			const struct appstore_module *m = &s->rec[i];
			if (!s->live[i] || !m->managed || !m->seq)
				continue;
			for (unsigned j = 0; j < APPSTORE_MAX && state->defer[j].seq; j++)
				if (m->seq == state->defer[j].seq && m->body_crc == state->defer[j].crc)
					any = skip[i] = true;
		}
	}
	free(state);
	return any;
}
#endif
