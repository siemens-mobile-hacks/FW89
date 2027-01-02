/* SPDX-License-Identifier: MIT */
#include <fw89/system/fs.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <time.h>
#include <mbedtls/sha256.h>
#include <fw89/app.h>
#include <fw89/system/fetch.h>
#if defined(__NuttX__) || defined(FW89_RELEASE_TEST)
#include "release.h"
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <fw89/fs.h>
#include <safefile/safefile.h>

#include "miniz.h"
#include "pkgzip.h"

bool fw89_release_enabled(void) {
	return true;
}

static void encode(char out[65], const unsigned char hash[32]) {
	static const char digits[] = "0123456789abcdef";
	for (unsigned i = 0; i < 32; i++) {
		out[2 * i] = digits[hash[i] >> 4];
		out[2 * i + 1] = digits[hash[i] & 15];
	}
	out[64] = 0;
}

static int verify(char *body, size_t len, char digest[65]) {
	unsigned char hash[32];
	if (!len || len > 65536 || memchr(body, 0, len))
		return -EINVAL;
	if (mbedtls_sha256((unsigned char *)body, len, hash, 0))
		return -EIO;
	encode(digest, hash);
	return 0;
}

void fw89_release_free(struct fw89_release *u) {
	if (u) {
		free(u->original);
		free(u->body);
		free(u->exports);
	}
	free(u);
}

int fw89_release_open(struct fw89_release **out, char *body, size_t len, const struct url *endpoint,
        const char *platform, const char *channel, const char *commit) {
	struct fw89_release *u = calloc(1, sizeof(*u));
	if (!u) {
		free(body);
		return -ENOMEM;
	}
	u->original = body;
	u->len = len;
	u->endpoint = *endpoint;
	snprintf(u->commit, sizeof(u->commit), "%s", commit);
	int ret = verify(body, len, u->r.digest);
	if (!ret) {
		u->body = malloc(len);
		if (!u->body)
			ret = -ENOMEM;
		else
			ret = sdk_release_parse(&u->r, memcpy(u->body, body, len), len, false);
	}
	if (!ret && (strcmp(platform, u->r.platform) || strcmp(channel, u->r.channel)))
		ret = -EPROTO;
	if (ret)
		fw89_release_free(u);
	else
		*out = u;
	return ret;
}

const char *fw89_release_commit(const struct fw89_release *u) {
	return u->r.commit;
}

const char *fw89_release_exports(const struct fw89_release *u) {
	return u->r.export_hash;
}

int fw89_release_load_exports(struct fw89_release *u, char *body, size_t len) {
	char digest[65];
	if (u->exports || verify(body, len, digest) || strcmp(digest, u->r.export_hash)) {
		free(body);
		return -EBADMSG;
	}
	int ret = sdk_release_parse(&u->r, body, len, true);
	if (ret) {
		u->r.nexports = u->r.nabi = 0;
		free(body);
	} else
		u->exports = body;
	return ret;
}

int fw89_release_cached(char **body, size_t *len) {
	int ret = sdk_cached_body(body, len);
	if (ret)
		return ret;
	struct release_state *state = malloc(sizeof(*state));
	char digest[65];
	if (!state || sdk_state_load(state) || verify(*body, *len, digest) ||
	        strcmp(state->pending, digest)) {
		free(*body);
		*body = NULL;
		ret = -EBADMSG;
	}
	free(state);
	return ret;
}

int fw89_release_check(struct fw89_release *u, unsigned mode, struct fw89_offer *offer) {
	int ret = sdk_release_check(u, mode);
	struct release *r = &u->r;
	memcpy(offer->blocked, r->blocked, sizeof(offer->blocked));
	if (ret)
		return ret;
	*offer = (struct fw89_offer){.bytes = r->bytes,
	        .core_bytes = r->firmware ? r->core_bytes : 0,
	        .changes = r->changes,
	        .resume = r->resume};
	memcpy(offer->sha, r->core, 65);
	memcpy(offer->removed, r->removed, sizeof(offer->removed));
	snprintf(offer->commit, sizeof(offer->commit), "%s", r->commit);
	for (unsigned i = 0; i < r->count;) {
		const char *bundle = r->items[i].part.bundle;
		bool needed = false;
		do {
			needed |= r->items[i++].install;
		} while (i < r->count && !strcmp(bundle, r->items[i].part.bundle));
		offer->apps += needed;
	}
	return 0;
}

#ifdef FW89_RELEASE_TEST
#define CARD_CACHE  "card/cache"
#define PHONE_CACHE "updates/packages"
#define PHONE_ROOT  "updates"
#define CARD_ROOT   "card"
#else
#define CARD_CACHE  FW89_FOLDER_CARD "/Downloads/.fw89-update"
#define PHONE_CACHE FW89_FOLDER_SYSTEM "/updates/packages"
#define PHONE_ROOT  FW89_FOLDER_PHONE
#define CARD_ROOT   FW89_FOLDER_CARD
#endif

static const char *directory(unsigned storage) {
	return storage == CARD_DISK ? CARD_CACHE : PHONE_CACHE;
}

static void cache_path(char path[160], unsigned storage, const char *sha) {
	snprintf(path, 160, "%s/%s.pkg89", directory(storage), sha);
}

/* Only our own digest-named staging files. An unreadable cache must not
 * prevent the user from stopping automatic retries. */
void sdk_clear_packages(unsigned storage) {
	if (storage == DIRECT)
		return;
	const char *base = directory(storage);
	DIR *dir = opendir(base);
	if (!dir)
		return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		const char *name = e->d_name;
		if (strspn(name, "0123456789abcdef") != 64 ||
		        (strcmp(name + 64, ".pkg89") && strcmp(name + 64, ".pkg89.tmp")))
			continue;
		char path[160];
		snprintf(path, sizeof(path), "%s/%.74s", base, name);
		unlink(path);
	}
	closedir(dir);
	rmdir(base);
}

static uint64_t rounded(uint64_t size, uint64_t unit) {
	return unit ? (size + unit - 1) / unit * unit : size;
}

static int cached_package(const char *path, const struct release_item *a);

/* Initial check includes the firmware. On retry, count only missing or
 * damaged packages and verify all cached inputs before requesting any. */
static bool fits(const struct release *r, unsigned storage, bool *missing) {
	uint64_t available, total, unit = 0;
	const char *base = storage == CARD_DISK ? CARD_ROOT : PHONE_ROOT;
	if (!fw89_fs_space(base, &available, &total, &unit))
		return false;
	uint64_t need = (!missing && r->firmware) ? rounded(r->core_bytes, unit) : 0;
	if (storage == PHONE_DISK && !r->resume && (!missing || r->firmware) &&
	        (r->changes || r->removals))
		need += rounded(sdk_consent_size(), unit);
	for (unsigned i = 0; i < r->count;) {
		unsigned first = i;
		const struct release_item *a = &r->items[first];
		bool needed = false;
		do {
			needed |= r->items[i++].install;
		} while (i < r->count && !strcmp(a->part.bundle, r->items[i].part.bundle));
		if (!needed)
			continue;
		if (missing) {
			char path[160];
			cache_path(path, storage, a->root);
			if (!cached_package(path, a))
				continue;
			unlink(path);
			missing[first] = true;
		}
		need += rounded(a->bytes, unit);
	}
	if (missing && need && !fw89_fs_space(base, &available, &total, NULL))
		return false;
	return need <= available;
}

int fw89_release_prepare(struct fw89_release *u, bool disk, bool card, bool *use_card) {
	struct release *r = &u->r;
	*use_card = false;
	if (r->resume)
		return r->firmware ? -EPROTO : 0;
	bool apps = r->changes || r->removals;
	if (apps) {
		int ret = sdk_cache_manifest(u);
		/* Without the packages on it the phone's disk needs space only for consent.
		 * The immutable digest remains the sole authority on a cache miss. */
		if (ret && disk && !card)
			return ret;
		ret = sdk_pending(r, true);
		if (ret && (!disk || card)) {
			sdk_clear_manifest();
			ret = sdk_pending(r, true);
		}
		if (ret) {
			sdk_clear_manifest();
			return ret;
		}
	}
	r->storage = DIRECT;
	if (!disk)
		return 0;
	for (unsigned dest = card ? CARD_DISK : PHONE_DISK; dest >= PHONE_DISK; dest--) {
		if (r->changes) {
			sdk_clear_packages(dest);
			if (safefile_mkdirs(directory(dest)))
				continue;
		}
		if (!fits(r, dest, NULL))
			continue;
		r->storage = dest;
		*use_card = dest == CARD_DISK;
		return 0;
	}
	sdk_clear_manifest();
	return -ENOSPC;
}

struct stage {
	struct safefile file;
	mbedtls_sha256_context hash;
	unsigned bytes;
	void (*received)(unsigned);
};

static int stage_write(void *ctx, const char *data, size_t n) {
	struct stage *st = ctx;
	if (mbedtls_sha256_update(&st->hash, (const unsigned char *)data, n))
		return -EIO;
	int ret = safefile_write(&st->file, data, n);
	if (!ret) {
		st->bytes += (unsigned)n;
		if (st->received)
			st->received((unsigned)n);
	}
	return ret;
}

static bool matches(mbedtls_sha256_context *hash, const char *expected) {
	uint8_t digest[32];
	char hex[65];
	if (mbedtls_sha256_finish(hash, digest))
		return false;
	encode(hex, digest);
	return !strcmp(hex, expected);
}

static int cached_package(const char *path, const struct release_item *a) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	mbedtls_sha256_context hash;
	mbedtls_sha256_init(&hash);
	int ret = mbedtls_sha256_starts(&hash, 0);
	char buf[2048];
	unsigned total = 0;
	while (!ret) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (!n)
			break;
		if (n < 0 || (size_t)n > a->bytes - total) {
			ret = -EIO;
			break;
		}
		total += (unsigned)n;
		ret = mbedtls_sha256_update(&hash, (unsigned char *)buf, (size_t)n);
	}
	bool ok = !ret && total == a->bytes && matches(&hash, a->root);
	mbedtls_sha256_free(&hash);
	close(fd);
	return ok ? 0 : -EBADMSG;
}

static bool unwanted(const struct fw89_release *u) {
	return u->stop && atomic_load(u->stop);
}

/* A transfer that the phone didn't end itself. */
static bool transfer_failed(struct fetch_result *fault, const struct fetch_result *res) {
	if (res->err == -ECANCELED ||
	        (!res->err && res->status == 200 && !res->incomplete && !res->truncated))
		return false;
	*fault = *res;
	fault->body = NULL;
	return true;
}

static int stage_one(struct fw89_release *u, const struct release_item *a) {
	char path[160];
	cache_path(path, u->r.storage, a->root);
	struct url url = u->endpoint;
	int n = snprintf(url.path, sizeof(url.path), "%s/files/%s.pkg89", u->endpoint.path, a->root);
	if (n < 0 || (size_t)n >= sizeof(url.path))
		return -ENAMETOOLONG;
	struct stage st = {.received = u->received};
	int ret = safefile_begin(&st.file, path);
	if (ret)
		return ret;
	mbedtls_sha256_init(&st.hash);
	struct fetch_sink sink = {.ctx = &st, .write = stage_write, .size = a->bytes};
	if (mbedtls_sha256_starts(&st.hash, 0))
		ret = -EIO;
	else {
		fetch *request = fetch_stream(&url, 80, &ret, &sink);
		if (request) {
			struct fetch_result result;
			struct fetch_progress progress;
			for (fetch_get(request, &progress); !progress.finished; fetch_get(request, &progress)) {
				if (unwanted(u)) {
					fetch_cancel(request);
					break;
				}
				nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
			}
			ret = fetch_finish(request, &result);
			free(result.body);
			if (transfer_failed(&u->fault, &result))
				ret = ret ? ret : -EIO;
			else if (!ret && (st.bytes != a->bytes || !matches(&st.hash, a->root)))
				ret = -EBADMSG;
		}
	}
	mbedtls_sha256_free(&st.hash);
	if (!ret)
		return safefile_commit(&st.file);
	safefile_abort(&st.file);
	return ret;
}

static bool card_gone(const struct release *r) {
	return r->storage == CARD_DISK && access(CARD_ROOT, F_OK);
}

/* No flash mutation until every needed ZIP is complete and verified. */
static int stage_all(struct fw89_release *u) {
	struct release *r = &u->r;
	if (!r->changes || r->storage == DIRECT)
		return 0;
	if (card_gone(r))
		return -ENODEV;
	int ret = safefile_mkdirs(directory(r->storage));
	bool missing[APPSTORE_MAX] = {0};
	if (!ret && !fits(r, r->storage, missing))
		return -ENOSPC;
	for (unsigned i = 0; !ret && i < r->count;) {
		if (unwanted(u))
			return -ECANCELED;
		unsigned first = i;
		bool needed = false;
		do {
			needed |= r->items[i++].install;
		} while (i < r->count && !strcmp(r->items[first].part.bundle, r->items[i].part.bundle));
		if (missing[first])
			ret = stage_one(u, &r->items[first]);
		else if (needed && u->cached)
			u->cached(r->items[first].bytes);
	}
	return ret && card_gone(r) ? -ENODEV : ret;
}

bool fw89_release_offline(const struct fw89_release *u) {
	const struct release *r = &u->r;
	if (r->storage == DIRECT)
		return false;
	for (unsigned i = 0; i < r->count && !card_gone(r); i++) {
		char path[160];
		cache_path(path, r->storage, r->items[i].root);
		if (r->items[i].install && access(path, F_OK))
			return false;
	}
	return true;
}

/* Borrow one HTTP buffer until the flash writer consumes it. No download
 * file, seeking, range requests or whole-member allocation are needed. */
struct reader {
	int fd;
	bool disk;
	sem_t ready, consumed;
	atomic_bool stop;
	const atomic_bool *unwanted;
	const char *ptr;
	size_t available, supplied;
	uint32_t left;
	fetch *request;
	void (*received)(unsigned);
	mbedtls_sha256_context sha;
	struct zip_member entry;
	tinfl_decompressor inflater;
	uint8_t input[4096], block[32768], checks[16384];
	char manifest[8193];
	unsigned offset, filled, check, end;
	size_t next, ninput;
	uint32_t crc;
	bool done;
	const char *package, *bins[32];
	unsigned nbins;
	const char *names[APPSTORE_PKG_FILES];
	uint32_t lengths[APPSTORE_PKG_FILES];
	unsigned files, file, pad;
	bool opened, resources, skip_tail;
	const char *final_digest;
};

unsigned sdk_release_workspace(void) {
	return sizeof(struct reader);
}

static int wait_for(sem_t *sem) {
	while (sem_wait(sem))
		if (errno != EINTR)
			return -errno;
	return 0;
}
static int provide(void *ctx, const char *data, size_t len) {
	struct reader *in = ctx;
	if (!len)
		return 0;
	if (atomic_load(&in->stop))
		return -ECANCELED;
	in->ptr = data;
	in->supplied = len;
	sem_post(&in->ready);
	int ret = wait_for(&in->consumed);
	return atomic_load(&in->stop) ? -ECANCELED : ret;
}
static int raw(struct reader *in, void *dst, uint32_t n) {
	if (n > in->left)
		return -EBADMSG;
	uint8_t *p = dst;
	while (n) {
		if (in->disk) {
			ssize_t got = read(in->fd, p, n);
			if (got <= 0 || mbedtls_sha256_update(&in->sha, p, (size_t)got))
				return -EIO;
			n -= (uint32_t)got;
			in->left -= (uint32_t)got;
			p += got;
			continue;
		}
		if (!in->available) {
			for (;;) {
				struct timespec end;
				if (in->unwanted && atomic_load(in->unwanted))
					return -ECANCELED;
				clock_gettime(CLOCK_REALTIME, &end);
				end.tv_sec++;
				if (!sem_timedwait(&in->ready, &end)) {
					in->available = in->supplied;
					break;
				}
				if (errno == EINTR)
					continue;
				if (errno != ETIMEDOUT)
					return -errno;
				struct fetch_progress progress;
				fetch_get(in->request, &progress);
				if (progress.finished)
					return -EIO;
			}
		}
		uint32_t k = n < in->available ? n : (uint32_t)in->available;
		memcpy(p, in->ptr, k);
		in->ptr += k;
		in->available -= k;
		if (!in->available)
			sem_post(&in->consumed);
		if (mbedtls_sha256_update(&in->sha, p, k))
			return -EIO;
		p += k;
		n -= k;
		in->left -= k;
		if (in->received)
			in->received(k);
	}
	return 0;
}

/* The sequential profile has known sizes and no data descriptors or extras.
 * The disk reader uses the ZIP central directory and accepts ordinary ZIPs. */
static int header(struct reader *in, const char *name) {
	uint8_t h[30];
	char text[PKG_MEMBER_MAX + 1];
	int ret = raw(in, h, sizeof(h));
	if (ret)
		return ret;
	unsigned len = rd16(h + 26);
	if (rd32(h) != 0x04034b50 || (rd16(h + 6) & ~2048u) || rd16(h + 28) || len > PKG_MEMBER_MAX ||
	        len != strlen(name))
		return -EBADMSG;
	ret = raw(in, text, len);
	if (ret || memcmp(text, name, len))
		return ret ? ret : -EBADMSG;
	struct zip_member *m = &in->entry;
	m->method = rd16(h + 8);
	m->crc = rd32(h + 14);
	m->csize = rd32(h + 18);
	m->usize = rd32(h + 22);
	if ((m->method != 0 && m->method != 8) || m->csize > in->left || m->usize > PKG_MAX ||
	        (!m->method && m->csize != m->usize))
		return -EBADMSG;
	in->offset = in->filled = in->crc = 0;
	in->next = in->ninput = 0;
	in->done = false;
	tinfl_init(&in->inflater);
	return 0;
}
static int stored(struct reader *in, const char *name, void *buf, unsigned max, unsigned *size) {
	int ret = header(in, name);
	if (ret)
		return ret;
	*size = in->entry.usize;
	if (in->entry.method || *size > max)
		return -EBADMSG;
	ret = raw(in, buf, *size);
	if (!ret && mz_crc32(0, buf, *size) != in->entry.crc)
		ret = -EBADMSG;
	return ret;
}
static int inflate_block(struct reader *in) {
	struct zip_member *m = &in->entry;
	for (;;) {
		if (in->next == in->ninput && m->csize) {
			unsigned k = m->csize > sizeof(in->input) ? sizeof(in->input) : m->csize;
			int ret = raw(in, in->input, k);
			if (ret)
				return ret;
			m->csize -= k;
			in->next = 0;
			in->ninput = k;
		}
		size_t used = in->ninput - in->next, got = sizeof(in->block) - in->filled;
		tinfl_status st = tinfl_decompress(&in->inflater, in->input + in->next, &used, in->block,
		        in->block + in->filled, &got, m->csize ? TINFL_FLAG_HAS_MORE_INPUT : 0);
		in->next += used;
		in->filled += (unsigned)got;
		if (st == TINFL_STATUS_DONE) {
			in->done = true;
			return m->csize || in->next != in->ninput ? -EBADMSG : 0;
		}
		if (st == TINFL_STATUS_HAS_MORE_OUTPUT && in->filled == sizeof(in->block))
			return 0;
		if (st != TINFL_STATUS_NEEDS_MORE_INPUT || !m->csize || in->next != in->ninput)
			return -EBADMSG;
	}
}
/* A full window doubles as the DEFLATE dictionary. Expose it to the
 * relocator only after the digest of these uncompressed bytes matches. */
static int block(struct reader *in) {
	struct zip_member *m = &in->entry;
	unsigned want = m->usize > sizeof(in->block) ? sizeof(in->block) : m->usize;
	in->offset = in->filled = 0;
	if (in->done)
		return -EBADMSG;
	if (m->method) {
		int ret = inflate_block(in);
		if (ret)
			return ret;
	} else {
		int ret = raw(in, in->block, want);
		if (ret)
			return ret;
		in->filled = want;
		in->done = want == m->usize;
	}
	if (in->filled != want || (in->done && want != m->usize))
		return -EBADMSG;
	if (want) {
		uint8_t digest[32];
		if (in->check + 32 > in->end || mbedtls_sha256(in->block, want, digest, 0) ||
		        memcmp(digest, in->checks + in->check, 32))
			return -EBADMSG;
		in->check += 32;
		in->crc = (uint32_t)mz_crc32(in->crc, in->block, want);
	}
	m->usize -= want;
	return !m->usize && in->crc != m->crc ? -EBADMSG : 0;
}
static int take(void *ctx, void *dst, uint32_t n) {
	struct reader *in = ctx;
	uint8_t *p = dst;
	if (!n) {
		if (in->offset != in->filled || in->entry.usize)
			return -EBADMSG;
		return in->done ? 0 : block(in);
	}
	while (n) {
		if (in->offset == in->filled) {
			int ret = block(in);
			if (ret || !in->filled)
				return ret ? ret : -EBADMSG;
		}
		unsigned k = in->filled - in->offset;
		if (k > n)
			k = n;
		if (p) {
			memcpy(p, in->block + in->offset, k);
			p += k;
		}
		in->offset += k;
		n -= k;
	}
	return 0;
}

static int open_file(struct reader *in) {
	char name[PKG_MEMBER_MAX + 1];
	int len = snprintf(name, sizeof(name), "share/%s", in->names[in->file]);
	if (len < 0 || (size_t)len >= sizeof(name))
		return -EBADMSG;
	int ret = header(in, name);
	if (ret || in->entry.usize != in->lengths[in->file])
		return ret ? ret : -EBADMSG;
	in->opened = true;
	return block(in);
}
static int files(void *ctx, void *dst, uint32_t n) {
	struct reader *in = ctx;
	uint8_t *p = dst;
	bool last = !n;
	while (n || last) {
		if (in->pad) {
			if (last)
				return -EBADMSG;
			unsigned k = in->pad > n ? n : in->pad;
			memset(p, 0, k);
			in->pad -= k;
			n -= k;
			p += k;
			continue;
		}
		if (in->file == in->files)
			return last ? 0 : -EBADMSG;
		if (!in->opened) {
			int ret = open_file(in);
			if (ret)
				return ret;
		}
		uint32_t k = in->entry.usize + in->filled - in->offset;
		if (!k) {
			int ret = take(in, NULL, 0);
			if (ret)
				return ret;
			in->pad = (0u - in->lengths[in->file++]) & 3u;
			in->opened = false;
			continue;
		}
		if (last)
			return -EBADMSG;
		if (k > n)
			k = n;
		int ret = take(in, p, k);
		if (ret)
			return ret;
		p += k;
		n -= k;
	}
	return 0;
}
/* What the manifest, which becomes strings, says is in the package. */
static int contents(struct reader *in) {
	unsigned lengths = 0, need = 0;
	char *next = NULL;
	for (char *line = strtok_r(in->manifest, "\n", &next); line;
	        line = strtok_r(NULL, "\n", &next)) {
		if (!strncmp(line, "name=", 5)) {
			if (in->package)
				return -EBADMSG;
			in->package = line + 5;
		} else if (!strncmp(line, "bin=", 4)) {
			if (in->nbins >= sizeof(in->bins) / sizeof(in->bins[0]) || in->files)
				return -EBADMSG;
			in->bins[in->nbins++] = line + 4;
		} else if (!strncmp(line, "res=", 4)) {
			if (in->files >= APPSTORE_PKG_FILES || !line[4] || strchr(line + 4, '/'))
				return -EBADMSG;
			in->names[in->files++] = line + 4;
		} else if (!strncmp(line, "length=", 7)) {
			char *end;
			unsigned long n = strtoul(line + 7, &end, 10);
			if (*end || n > PKG_MAX || lengths >= in->nbins + in->files)
				return -EBADMSG;
			if (lengths >= in->nbins)
				in->lengths[lengths - in->nbins] = (uint32_t)n;
			need += (unsigned)((n + 32767) / 32768) * 32;
			lengths++;
		}
	}
	return in->package && lengths == in->nbins + in->files && need == in->end ? 0 : -EBADMSG;
}
static int index_package(struct reader *in, struct release_item *items, unsigned count) {
	unsigned len = 0;
	int ret = stored(in, "manifest", in->manifest, sizeof(in->manifest) - 1, &len);
	if (!ret)
		ret = stored(in, "checksums", in->checks, sizeof(in->checks), &in->end);
	if (ret)
		return ret;
	uint8_t digest[32];
	char hex[65];
	mbedtls_sha256_context sha;
	mbedtls_sha256_init(&sha);
	ret = mbedtls_sha256_starts(&sha, 0) ||
	      mbedtls_sha256_update(&sha, (uint8_t *)in->manifest, len) ||
	      mbedtls_sha256_update(&sha, in->checks, in->end) || mbedtls_sha256_finish(&sha, digest);
	mbedtls_sha256_free(&sha);
	if (ret)
		return -EIO;
	encode(hex, digest);
	if (strcmp(hex, items->index) || memchr(in->manifest, 0, len) ||
	        strncmp(in->manifest, "fw89-package=2\n", 15))
		return -EBADMSG;
	ret = contents(in);
	if (ret)
		return ret;
	if (strcmp(in->package, items->part.bundle) || in->nbins + (in->files != 0) != count ||
	        (in->files && items[in->nbins].part.kind != APPSTORE_RESOURCES))
		return -EBADMSG;
	for (unsigned i = 0; i < in->nbins; i++) {
		char name[64];
		snprintf(name, sizeof(name), "modules/%s.bin", items[i].part.name);
		if (items[i].part.kind == APPSTORE_RESOURCES || strcmp(name, in->bins[i]))
			return -EBADMSG;
	}
	return 0;
}
/* The flash writer asks for zero bytes immediately before committing
 * the record. Keep the last changed receipt invisible until the full
 * package, including the ZIP directory, matches the approved digest. */
static int read_part(void *ctx, void *dst, uint32_t n) {
	struct reader *in = ctx;
	int ret = in->resources ? files(in, dst, n) : take(in, dst, n);
	if (ret || n || !in->final_digest)
		return ret;
	if (in->left < 22 || (!in->skip_tail && (in->check != in->end || in->left > 131072)))
		return -EBADMSG;
	while (in->left) {
		ret = raw(in, in->block, in->left > sizeof(in->block) ? sizeof(in->block) : in->left);
		if (ret)
			return ret;
	}
	uint8_t digest[32];
	char hex[65];
	if (mbedtls_sha256_finish(&in->sha, digest))
		return -EIO;
	encode(hex, digest);
	return strcmp(hex, in->final_digest) ? -EBADMSG : 0;
}
static int start_writing(struct fw89_release *u, struct appstore *s, bool *started) {
	if (*started)
		return 0;
	int ret = u->writing ? u->writing() : 0;
	if (ret)
		return ret;
	*started = true;
	return release_reclaim(&u->r, s);
}
static int consume(struct reader *in, struct fw89_release *u, struct appstore *s,
        struct release_item *items, unsigned count, bool *started) {
	int ret = index_package(in, items, count);
	/* The remaining records after the last change are already installed.
	 * Include their compressed bytes in the final digest without inflating. */
	while (count && !items[count - 1].install) {
		in->skip_tail = true;
		count--;
	}
	for (unsigned i = 0; !ret && i < count; i++) {
		struct appstore_part *p = &items[i].part;
		bool res = p->kind == APPSTORE_RESOURCES;
		if (res)
			ret = open_file(in);
		else {
			char name[64];
			snprintf(name, sizeof(name), "modules/%s.bin", p->name);
			ret = header(in, name);
			if (!ret)
				ret = block(in);
		}
		if (ret)
			break;
		if (!items[i].install) {
			unsigned n = res ? in->files : 1;
			for (unsigned j = 0; j < n && !ret; j++) {
				if (j) {
					in->file = j;
					ret = open_file(in);
				}
				if (!ret)
					ret = take(in, NULL, in->entry.usize + in->filled);
				if (!ret)
					ret = take(in, NULL, 0);
			}
			continue;
		}
		ret = start_writing(u, s, started);
		if (ret)
			break;
		in->resources = res;
		in->final_digest = i + 1 == count ? items->root : NULL;
		ret = res ? appstore_stream_files(s, p, in->files, in->names, in->lengths, read_part, in)
		          : appstore_stream(s, p, read_part, in);
	}
	return ret;
}
/* Lets WORK take the file at URL while it arrives. */
static int receive(struct reader *in, const struct url *url, struct fetch_result *fault,
        int (*work)(void *), void *ctx) {
	if (sem_init(&in->ready, 0, 0))
		return -errno;
	if (sem_init(&in->consumed, 0, 0)) {
		int err = -errno;
		sem_destroy(&in->ready);
		return err;
	}
	mbedtls_sha256_init(&in->sha);
	struct fetch_sink sink = {.write = provide, .ctx = in, .size = in->left};
	int ret = mbedtls_sha256_starts(&in->sha, 0);
	if (!ret)
		in->request = fetch_stream(url, 80, &ret, &sink);
	if (in->request) {
		ret = work(ctx);
		if (ret) {
			atomic_store(&in->stop, true);
			sem_post(&in->consumed);
			fetch_cancel(in->request);
		}
		struct fetch_result result;
		int err = fetch_finish(in->request, &result);
		if (transfer_failed(fault, &result) && !ret)
			ret = err ? err : -EIO;
		free(result.body);
	}
	mbedtls_sha256_free(&in->sha);
	sem_destroy(&in->ready);
	sem_destroy(&in->consumed);
	return ret;
}
struct consumed {
	struct reader *in;
	struct fw89_release *u;
	struct appstore *s;
	struct release_item *items;
	unsigned count;
	bool *started;
};
static int consume_received(void *ctx) {
	struct consumed *c = ctx;
	return consume(c->in, c->u, c->s, c->items, c->count, c->started);
}
static int package(struct fw89_release *u, struct appstore *s, struct release_item *items,
        unsigned count, bool *started) {
	struct url url = u->endpoint;
	int n = snprintf(
	        url.path, sizeof(url.path), "%s/files/%s.pkg89", u->endpoint.path, items->root);
	if (n < 0 || (size_t)n >= sizeof(url.path))
		return -ENAMETOOLONG;
	struct reader *in = calloc(1, sizeof(*in));
	if (!in)
		return -ENOMEM;
	in->left = items->bytes;
	if (u->r.storage != DIRECT) {
		char path[160];
		cache_path(path, u->r.storage, items->root);
		in->disk = true;
		in->fd = open(path, O_RDONLY);
		if (in->fd < 0) {
			int err = -errno;
			free(in);
			return err;
		}
		mbedtls_sha256_init(&in->sha);
		int ret = mbedtls_sha256_starts(&in->sha, 0) ? -EIO
		                                             : consume(in, u, s, items, count, started);
		mbedtls_sha256_free(&in->sha);
		close(in->fd);
		free(in);
		return ret;
	}
	in->received = u->received;
	struct consumed c = {in, u, s, items, count, started};
	int ret = receive(in, &url, &u->fault, consume_received, &c);
	free(in);
	return ret;
}

struct single {
	struct reader *in;
	struct appstore *s;
	struct sdk_package_stream *p;
};
static int begin_writing(struct sdk_package_stream *p, bool *started) {
	int ret = *started ? 0 : p->writing();
	*started |= !ret;
	return ret;
}
static int consume_single(void *ctx) {
	struct single *one = ctx;
	struct reader *in = one->in;
	struct sdk_package_stream *p = one->p;
	unsigned len = 0;
	int ret = stored(in, "manifest", in->manifest, sizeof(in->manifest) - 1, &len);
	if (!ret && memchr(in->manifest, 0, len))
		ret = -EBADMSG;
	if (!ret)
		ret = p->accept(in->manifest, len);
	if (!ret)
		ret = stored(in, "checksums", in->checks, sizeof(in->checks), &in->end);
	if (!ret)
		ret = contents(in);
	if (!ret && !in->nbins && !in->files)
		ret = -EBADMSG;
	p->parts = in->nbins + (in->files != 0);
	bool started = false;
	for (unsigned i = 0; !ret && i < in->nbins; i++) {
		struct appstore_part part;
		char name[64];
		ret = header(in, in->bins[i]);
		uint32_t size = in->entry.usize;
		if (!ret)
			ret = block(in);
		if (!ret)
			ret = appstore_bin_head(in->block, in->filled, size, &part);
		if (ret)
			break;
		snprintf(name, sizeof(name), "modules/%s.bin", part.name);
		if (strcmp(name, in->bins[i]) || strcmp(part.bundle, in->package))
			return -EBADMSG;
		part.over = true;
		in->final_digest = i + 1 == in->nbins && !in->files ? p->sha : NULL;
		ret = begin_writing(p, &started);
		if (!ret)
			ret = appstore_stream(one->s, &part, read_part, in);
		if (!ret)
			strcpy(p->last, part.name);
	}
	if (!ret && in->files) {
		struct appstore_part part = {.over = true, .kind = APPSTORE_RESOURCES};
		if (strlen(in->package) >= sizeof(part.bundle))
			return -EBADMSG;
		strcpy(part.bundle, in->package);
		ret = open_file(in);
		in->resources = true;
		in->final_digest = p->sha;
		if (!ret)
			ret = begin_writing(p, &started);
		if (!ret)
			ret = appstore_stream_files(
			        one->s, &part, in->files, in->names, in->lengths, read_part, in);
	} else if (!ret) { /* those of the old version */
		ret = appstore_install_resources(one->s, in->package, 0, NULL, NULL, NULL, NULL, 0);
	}
	if (started)
		appstore_relink(one->s);
	return ret;
}
int sdk_package_stream(struct appstore *s, struct sdk_package_stream *p) {
	struct reader *in = calloc(1, sizeof(*in));
	if (!in)
		return -ENOMEM;
	in->left = p->bytes;
	in->received = p->received;
	in->unwanted = p->stop;
	int ret = receive(in, &p->url, &p->fault, consume_single, &(struct single){in, s, p});
	free(in);
	return ret;
}

int sdk_release_apply(struct appstore *s, struct fw89_release *u) {
	struct release *r = &u->r;
	if (s->next_seq != r->sequence)
		return -EAGAIN;
	if (!r->changes && !r->removals && !r->resume)
		return 0;
	int ret = 0;
	if (!r->resume && !r->firmware)
		ret = sdk_pending(r, false);
	if (!ret)
		ret = stage_all(u);
	if (!ret && !r->resume && r->firmware)
		ret = sdk_pending(r, false);
	if (ret && r->firmware) {
		sdk_clear_packages(r->storage);
		sdk_clear_manifest();
	}
	if (ret || r->firmware)
		return ret;
	bool started = false;
	for (unsigned i = 0; i < r->count && !ret;) {
		unsigned first = i;
		bool needed = false;
		do {
			needed |= r->items[i++].install;
		} while (i < r->count && !strcmp(r->items[first].part.bundle, r->items[i].part.bundle));
		if (needed)
			ret = package(u, s, &r->items[first], i - first, &started);
	}
	if (!ret)
		ret = start_writing(u, s, &started);
	if (!ret)
		ret = release_finish(r, s);
	if (!ret) {
		ret = sdk_pending(NULL, false);
		if (!ret)
			sdk_clear_packages(r->storage);
	}
	return ret;
}
#else
/* Host UI previews have no flash. */
#include <fw89/system/release.h>
#include "sdk_port.h"
const char *fw89_release_commit(const struct fw89_release *u) {
	(void)u;
	return "";
}
const char *fw89_release_exports(const struct fw89_release *u) {
	(void)u;
	return NULL;
}
int fw89_release_load_exports(struct fw89_release *u, char *body, size_t len) {
	(void)u;
	(void)len;
	free(body);
	return -ENOSYS;
}
int fw89_release_cached(char **body, size_t *len) {
	(void)body;
	(void)len;
	return -ENOSYS;
}
int fw89_release_prepare(struct fw89_release *u, bool disk, bool card, bool *use_card) {
	(void)u;
	(void)disk;
	(void)card;
	(void)use_card;
	return -ENOSYS;
}
bool fw89_release_enabled(void) {
	return false;
}
void fw89_release_free(struct fw89_release *u) {
	(void)u;
}
int fw89_release_open(struct fw89_release **out, char *body, size_t len, const struct url *endpoint,
        const char *platform, const char *channel, const char *commit) {
	(void)out;
	(void)len;
	(void)endpoint;
	(void)platform;
	(void)channel;
	(void)commit;
	free(body);
	return -ENOSYS;
}
int fw89_release_check(struct fw89_release *u, unsigned mode, struct fw89_offer *offer) {
	(void)u;
	(void)mode;
	(void)offer;
	return -ENOSYS;
}
int fw89_release_run(fw89_screen *s, struct fw89_release *u, const char *title,
        void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	(void)u;
	(void)title;
	(void)done;
	return -ENOSYS;
}
const char *fw89_release_running(void) {
	return NULL;
}
int fw89_release_show(fw89_screen *s, void (*done)(fw89_screen *, int, const char *)) {
	(void)s;
	(void)done;
	return -ENOENT;
}
int fw89_release_cancel(void) {
	return -ENOSYS;
}
int sdk_release_approved(void) {
	return 0;
}
bool fw89_release_pending(char digest[65], char channel[8], unsigned *mode) {
	(void)digest;
	(void)channel;
	(void)mode;
	return false;
}
bool fw89_release_offline(const struct fw89_release *u) {
	(void)u;
	return false;
}
const struct fetch_result *fw89_release_fault(void) {
	return NULL;
}
#endif
