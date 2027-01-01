/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include <fw89/system/fs.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/system/fetch.h>
#include "release.h"
#include <psa/crypto.h>
#include <mbedtls/psa_util.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#include <pthread.h>
#include <stdatomic.h>
static unsigned char flash[16 << 20];
static uint32_t base = 0xa1000000u;
static struct appstore store;
static unsigned requests, corrupt, corrupt_at = 40000, truncate_at;
static bool fail_program, fail_erase;
static char path[256];
static unsigned verified;
static uint64_t available = 1 << 24;
bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	*total = *avail = available;
	if (unit)
		*unit = 4096;
	return true;
}
/* The phone's disk has no room: for anything, or for a file of this length. */
static bool disk_full;
static size_t too_long;
ssize_t write(int fd, const void *buf, size_t n) {
	struct iovec v = {.iov_base = (void *)buf, .iov_len = n};
	if (fd > 2 && (disk_full || n == too_long)) {
		errno = ENOSPC;
		return -1;
	}
	return writev(fd, &v, 1);
}
static void received(unsigned bytes) {
	verified += bytes;
}

static char *load(const char *name, size_t *len) {
	FILE *file = fopen(name, "rb");
	assert(file);
	unsigned char *data = calloc(65537, 1);
	assert(data);
	*len = fread(data, 1, 65536, file);
	fclose(file);
	return (char *)data;
}

struct fetch {
	pthread_t thread;
	struct fetch_sink sink;
	atomic_bool finished, cancelled;
	int err;
};
static int answer = 200;
static bool pull_card;           /* before the next package */
static atomic_bool *stop_during; /* set after a package's first bytes, whose rest never comes */
static void *send_package(void *ctx) {
	fetch *f = ctx;
	FILE *file = fopen(path, "rb");
	assert(file);
	assert(!pull_card || !rename("card", "pulled"));
	unsigned at = 0;
	char bytes[733];
	size_t n;
	while (answer == 200 && (n = fread(bytes, 1, sizeof(bytes), file))) {
		if (truncate_at && at + n > truncate_at)
			n = truncate_at - at;
		if (!n)
			break;
		if (requests == corrupt && at < corrupt_at && at + n >= corrupt_at)
			bytes[corrupt_at - at - 1] ^= 1;
		f->err = f->sink.write(f->sink.ctx, bytes, n);
		if (f->err)
			break;
		at += (unsigned)n;
		if (stop_during) {
			atomic_store(stop_during, true);
			for (unsigned i = 0; i < 1000 && !atomic_load(&f->cancelled); i++)
				nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
			f->err = atomic_load(&f->cancelled) ? -ECANCELED : -ETIMEDOUT;
			break;
		}
	}
	fclose(file);
	atomic_store(&f->finished, true);
	return NULL;
}
fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink) {
	(void)prio;
	(void)err;
	assert(!strncmp(u->path, "/files/", 7));
	strcpy(path, u->path + 7);
	requests++;
	fetch *f = calloc(1, sizeof(*f));
	assert(f);
	f->sink = *sink;
	assert(!pthread_create(&f->thread, NULL, send_package, f));
	return f;
}
void fetch_cancel(fetch *f) {
	atomic_store(&f->cancelled, true);
}
void fetch_get(fetch *f, struct fetch_progress *p) {
	p->finished = atomic_load(&f->finished);
}
int fetch_finish(fetch *f, struct fetch_result *res) {
	assert(!pthread_join(f->thread, NULL));
	*res = (struct fetch_result){.status = answer, .err = f->err};
	free(f);
	return res->err;
}
static const char *blocked_by = "";
int sdk_release_check(struct fw89_release *u, unsigned mode) {
	strcpy(u->r.blocked, blocked_by);
	if (*blocked_by)
		return -EPROTO;
	int ret = sdk_state_load(&u->r.state);
	return ret ? ret : release_plan(&u->r, &store, u->commit, mode);
}
static struct release *inventory;
static int resolve(void *ctx, const char *name, int kind, struct elfload_symbol *out) {
	(void)ctx;
	for (unsigned i = 0; i < inventory->nexports; i++) {
		if (strcmp(name, inventory->exports[i].name))
			continue;
		out->addr = (kind & ~APPSTORE_FIRMWARE) == APPSTORE_CONSOLE && inventory->exports[i].console
		                    ? inventory->exports[i].console
		                    : inventory->exports[i].addr;
		out->structs = inventory->exports[i].mask;
		return 0;
	}
	return -ENOENT;
}

static const uint8_t *map(void *ctx, uint32_t addr) {
	(void)ctx;
	assert(addr >= base && addr < base + sizeof(flash));
	return flash + (addr - base);
}
static int write_bytes(void *ctx, uint32_t addr, const void *src, size_t len) {
	unsigned char *dest = (unsigned char *)map(ctx, addr);
	for (size_t i = 0; i < len; i++)
		assert(dest[i] == 255);
	if (fail_program) {
		fail_program = false;
		memcpy(dest, src, len / 2);
		return -EIO;
	}
	memcpy(dest, src, len);
	return 0;
}
static int erase(void *ctx, uint32_t addr) {
	if (fail_erase) {
		fail_erase = false;
		memset((void *)map(ctx, addr), 255, 32768);
		return -EIO;
	}
	memset((void *)map(ctx, addr), 255, 65536);
	return 0;
}
static int blank(void *ctx, uint32_t addr) {
	(void)ctx;
	(void)addr;
	return 1;
}
static void mount_store(unsigned size) {
	struct appstore_flash f = {.nspans = 1,
	        .span = {{base, size, 65536, false}},
	        .map = map,
	        .program = write_bytes,
	        .erase = erase,
	        .blank = blank};
	struct appstore_env e = {.core_version = "0.104",
	        .core_id = 1,
	        .resolve_core = resolve,
	        .abi = inventory->abi,
	        .abi_count = inventory->nabi,
	        .data_window = 0x9f000000,
	        .data_window_size = 0x800000,
	        .hot_window = 0x9f800000,
	        .hot_window_size = 0x400000};
	assert(!appstore_mount(&store, &f, &e, false));
}

static void verify_resources(void) {
	static const char *const names[] = {"exact", "file", "stored", "empty"};
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		size_t len;
		char *expected = load(names[i], &len);
		uint32_t actual_len;
		const uint8_t *actual = appstore_resource(&store, "demo", names[i], &actual_len);
		assert(actual && actual_len == len && !memcmp(actual, expected, len));
		free(expected);
	}
}

static void deferred_records(struct fw89_release *u) {
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	struct fw89_offer offer;
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
	assert(!sdk_release_apply(&store, u));
	mount_store(sizeof(flash));
	struct appstore_module *old = &store.rec[0];
	old->receipt[0] ^= 1;
	assert(!release_plan(&u->r, &store, "abc1233", RELEASE_SYSTEM));
	assert(u->r.changes == 1 && !sdk_release_apply(&store, u));
	bool skip[APPSTORE_MAX] = {0};
	assert(sdk_deferred(&store, skip) && skip[0]);
	skip[0] = false;
	old->body_crc ^= 1;
	assert(!sdk_deferred(&store, skip) && !skip[0]);
	old->body_crc ^= 1;
	old->seq++;
	assert(!sdk_deferred(&store, skip) && !skip[0]);
	assert(!sdk_pending(NULL, false));
}

static void staged_retry(struct fw89_release *u) {
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	struct fw89_offer offer;
	bool card;
	unsigned prior = requests;
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
	assert(!fw89_release_prepare(u, true, false, &card));
	corrupt = prior + 1;
	assert(sdk_release_apply(&store, u) == -EBADMSG);
	corrupt = 0;
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.resume);
	available = 1;
	assert(sdk_release_apply(&store, u) == -ENOSPC && !store.writes && requests == prior + 1);
	available = 1 << 24;
	assert(!sdk_release_apply(&store, u) && requests == prior + 2);
	u->r.storage = DIRECT;
}
static void staged(struct fw89_release *u) {
	assert(!mkdir("card", 0700));
	struct fw89_offer offer;
	char digest[65], channel[8];
	unsigned mode;
	for (unsigned with_card = 0; with_card < 2; with_card++) {
		unsigned prior = requests;
		memset(flash, 255, sizeof(flash));
		mount_store(sizeof(flash));
		strcpy(u->commit, "abc1233");
		assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.core_bytes);
		bool card = false;
		available = offer.bytes - 1;
		assert(fw89_release_prepare(u, true, with_card, &card) == -ENOSPC);
		assert(requests == prior && !store.writes);
		available = 1 << 24;
		assert(!fw89_release_prepare(u, true, with_card, &card) && card == with_card);
		corrupt = requests + 1;
		assert(sdk_release_apply(&store, u) == -EBADMSG && !store.writes);
		assert(!sdk_state_load(&u->r.state) && !u->r.state.pending[0]);
		assert(access("updates/release.json", F_OK));
		corrupt = 0;
		assert(!fw89_release_prepare(u, true, with_card, &card) && card == with_card);
		assert(!sdk_release_apply(&store, u) && !store.writes && requests == prior + 2);
		char *body = NULL;
		size_t len;
		assert(!fw89_release_cached(&body, &len));
		assert(len == u->len && !memcmp(body, u->original, len));
		struct fw89_release *again = NULL;
		assert(!fw89_release_open(&again, body, len, &u->endpoint, "sgold", "stable", "abc1234"));
		FILE *changed = fopen("updates/release.json", "wb");
		assert(changed && fputs("{}\n", changed) >= 0 && !fclose(changed));
		assert(fw89_release_cached(&body, &len) == -EBADMSG);
		assert(!sdk_cache_manifest(again));
		mount_store(sizeof(flash));
		assert(!fw89_release_check(again, FW89_UPDATE_SYSTEM, &offer) && offer.resume &&
		        !offer.core_bytes);
		assert(again->r.storage == (with_card ? CARD_DISK : PHONE_DISK));
		assert(sdk_state_approval(digest, channel, &mode) == 2);
		/* It needs no connection: for its packages, or as the card with them is out. */
		assert(fw89_release_offline(again));
		assert(!rename(with_card ? "card" : "updates/packages", "away"));
		assert(fw89_release_offline(again) == with_card);
		assert(!with_card || sdk_release_apply(&store, again) == -ENODEV);
		assert(!rename("away", with_card ? "card" : "updates/packages"));
		assert(requests == prior + 2 && !store.writes);
		assert(!sdk_release_apply(&store, again) && requests == prior + 2);
		assert(fw89_release_cached(&body, &len) == -ENOENT);
		mount_store(sizeof(flash));
		verify_resources();
		fw89_release_free(again);
	}
	strcpy(u->commit, "abc1234");
	u->r.storage = DIRECT;
}

static bool leftovers(void) {
	return !access("updates/release.json", F_OK) || !access("updates/pending", F_OK);
}

/* The phone's disk is full, which is not the same as a full apps area. */
static void full_disk(struct fw89_release *u) {
	struct fw89_offer offer;
	bool card;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	strcpy(u->commit, "abc1233");
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.core_bytes);
	disk_full = true;
	assert(sdk_pending(&u->r, true) == -EDQUOT && sdk_cache_manifest(u) == -EDQUOT);
	for (unsigned way = 0; way < 3; way++) /* directly, downloaded to the phone, to the card */
		assert(fw89_release_prepare(u, way > 0, way == 2, &card) == -EDQUOT && !leftovers());
	/* There is room for the approval, but not for the plan. */
	disk_full = false;
	too_long = u->len;
	assert(!fw89_release_prepare(u, false, false, &card) && !leftovers());
	assert(!fw89_release_prepare(u, true, true, &card) && card && !leftovers());
	assert(fw89_release_prepare(u, true, false, &card) == -EDQUOT && !leftovers());
	too_long = 0;
	available = 1;
	assert(fw89_release_prepare(u, true, true, &card) == -ENOSPC && !leftovers());
	available = 1 << 24;
	strcpy(u->commit, "abc1234");
	u->r.storage = DIRECT;
}

static unsigned writings;
static int writing_ret;
static int writing(void) {
	writings++;
	assert(!store.writes);
	return writing_ret;
}

/* Apps are closed for the first change of the flash, not for what fails before it. */
static void before_writing(struct fw89_release *u) {
	struct fw89_offer offer;
	bool card;
	u->writing = writing;
	for (unsigned saved = 0; saved < 2; saved++) {
		unsigned prior = requests;
		writings = 0;
		memset(flash, 255, sizeof(flash));
		mount_store(sizeof(flash));
		assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.bytes);
		if (saved)
			assert(!fw89_release_prepare(u, true, true, &card) && card);
		answer = 404;
		u->fault = (struct fetch_result){0};
		assert(sdk_release_apply(&store, u) == -EIO && !writings && !store.writes);
		assert(u->fault.status == 404 && !u->fault.body && requests == prior + 1);
		answer = 200;
		assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.resume);
		assert(!fw89_release_offline(u));
		if (saved) {
			pull_card = true;
			assert(sdk_release_apply(&store, u) == -ENODEV && !writings);
			pull_card = false;
			assert(!rename("pulled", "card"));
		}
		writing_ret = -EBUSY;
		u->fault = (struct fetch_result){0};
		assert(sdk_release_apply(&store, u) == -EBUSY && writings == 1 && !store.writes);
		assert(!u->fault.status && !u->fault.err);
		writing_ret = 0;
		assert(!sdk_release_apply(&store, u) && writings == 2 && store.writes);
		mount_store(sizeof(flash));
		verify_resources();
	}
	u->writing = NULL;
	u->r.storage = DIRECT;
}

/* Its packages aren't wanted any more: before the first, and in the middle of one. */
static void given_up(struct fw89_release *u) {
	struct fw89_offer offer;
	atomic_bool stop = true;
	bool card;
	unsigned prior = requests;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	strcpy(u->commit, "abc1233");
	u->stop = &stop;
	for (unsigned during = 0; during < 2; during++) {
		assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.core_bytes);
		assert(!fw89_release_prepare(u, true, false, &card));
		stop_during = during ? &stop : NULL;
		assert(sdk_release_apply(&store, u) == -ECANCELED && !store.writes);
		assert(atomic_load(&stop) && requests == prior + during);
		assert(!sdk_state_load(&u->r.state) && !u->r.state.pending[0]);
		atomic_store(&stop, false);
	}
	stop_during = NULL;
	u->stop = NULL;
	strcpy(u->commit, "abc1234");
	u->r.storage = DIRECT;
}

/* No approval is not the same as one that can't be read. */
static void approval(struct fw89_release *u) {
	char digest[65] = "", channel[8] = "";
	unsigned mode = 9;
	assert(!sdk_state_approval(digest, channel, &mode) && !digest[0] && mode == 9);
	u->r.mode = RELEASE_APPS;
	assert(!sdk_pending(&u->r, false));
	assert(sdk_state_approval(digest, channel, &mode) == 1);
	assert(!strcmp(digest, u->r.digest) && !strcmp(channel, "stable") && mode == RELEASE_APPS);
	assert(!rename("updates/pending", "updates/kept") && !mkdir("updates/pending", 0700));
	assert(sdk_state_approval(digest, channel, &mode) < 0);
	assert(!rmdir("updates/pending") && !rename("updates/kept", "updates/pending"));
	assert(sdk_state_approval(digest, channel, &mode) == 1);
	assert(!sdk_pending(NULL, false) && !sdk_state_approval(digest, channel, &mode));
}

static void interrupted(struct fw89_release *u) {
	struct fw89_offer offer;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.bytes && !offer.resume);
	unsigned prior = requests;
	static const unsigned cuts[] = {12, 40000, 72000};
	for (unsigned i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
		truncate_at = cuts[i];
		verified = 0;
		assert(sdk_release_apply(&store, u) == -EIO);
		assert(verified == truncate_at);
		mount_store(sizeof(flash));
		assert(!appstore_has_package(&store, "demo"));
		assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.bytes && offer.resume);
	}
	truncate_at = 0;
	fail_program = true;
	assert(sdk_release_apply(&store, u) == -EIO && !fail_program);
	mount_store(sizeof(flash));
	assert(!appstore_has_package(&store, "demo"));
	assert(fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) == -EBUSY);
	assert(!rename("updates/pending", "updates/pending.tmp"));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.bytes && offer.resume);
	assert(!sdk_release_apply(&store, u));
	mount_store(sizeof(flash));
	verify_resources();
	uint32_t next = store.next_seq;
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && !offer.bytes && !offer.resume);
	assert(!sdk_release_apply(&store, u));
	assert(requests == prior + 5 && !store.writes && store.next_seq == next);
}

static void tail_failure(struct fw89_release *u) {
	struct fw89_offer offer;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.bytes && !offer.resume);
	unsigned prior = requests, total = offer.bytes;
	truncate_at = total - 8;
	verified = 0;
	assert(sdk_release_apply(&store, u) == -EIO && verified == truncate_at);
	truncate_at = 0;
	mount_store(sizeof(flash));
	assert(!appstore_has_package(&store, "demo"));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.resume &&
	        offer.bytes == total);
	corrupt = requests + 1;
	corrupt_at = total - 8;
	verified = 0;
	assert(sdk_release_apply(&store, u) == -EBADMSG && verified == total);
	mount_store(sizeof(flash));
	assert(!appstore_has_package(&store, "demo"));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.resume &&
	        offer.bytes == total);
	verified = 0;
	assert(!sdk_release_apply(&store, u));
	assert(requests == prior + 3 && verified == total);
	mount_store(sizeof(flash));
	verify_resources();
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && !offer.bytes && !offer.resume);
}

static void put_resource(const char *bundle, bool managed) {
	const char *names[] = {"personal"};
	const void *data[] = {"keep"};
	const uint32_t sizes[] = {4};
	store.e.managed = managed;
	assert(!appstore_install_resources(&store, bundle, 1, names, data, sizes, NULL, 0));
}

/* The target occupies two erase blocks. Change a byte in the first,
 * then in the last, and grow a smaller installation at the same address. */
static void replacement(struct fw89_release *u) {
	const char *names[] = {"exact", "file", "stored", "empty"};
	const void *data[4];
	uint32_t lengths[4];
	for (unsigned i = 0; i < 4; i++) {
		size_t len;
		data[i] = load(names[i], &len);
		lengths[i] = (uint32_t)len;
	}
	enum {
		FIRST,
		LAST,
		GROW,
		SHARED,
		CORRUPT,
		ERASE
	};
	for (unsigned test = FIRST; test <= ERASE; test++) {
		memset(flash, 255, sizeof(flash));
		unsigned capacity = (test == SHARED ? 3 : 2) * 65536;
		mount_store(capacity);
		store.e.managed = true;
		store.e.receipt[0] = 1;
		uint8_t *byte = (uint8_t *)data[1] + (test == LAST ? 50000 : 0);
		*byte ^= 1;
		assert(!appstore_install_resources(
		        &store, "demo", test == GROW ? 1 : 4, names, data, lengths, NULL, 0));
		*byte ^= 1;
		if (test == SHARED)
			put_resource("local", false);
		mount_store(capacity);
		struct fw89_offer offer;
		unsigned prior = requests;
		assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
		assert(u->r.items[0].part.replace_at == base && !u->r.reclaim &&
		        u->r.block_workspace >= 65536);
		assert(!store.writes && requests == prior);
		if (test == CORRUPT || test == ERASE) {
			if (test == CORRUPT) {
				corrupt = requests + 1;
				corrupt_at = offer.bytes - 1;
			} else
				fail_erase = true;
			assert(sdk_release_apply(&store, u) == (test == ERASE ? -EIO : -EBADMSG));
			mount_store(capacity);
			assert(!appstore_has_package(&store, "demo"));
			assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && offer.resume);
		}
		assert(!sdk_release_apply(&store, u));
		if (test == FIRST || test == SHARED)
			assert(store.work.erased == 1 && store.work.programmed < 81920);
		if (test == LAST || test == GROW)
			assert(store.work.erased == 2);
		mount_store(capacity);
		verify_resources();
		assert(store.live[0] && store.rec[0].addr == base && !strcmp(store.rec[0].bundle, "demo"));
		if (test == SHARED) {
			uint32_t len;
			const uint8_t *bytes = appstore_resource(&store, "local", "personal", &len);
			assert(bytes && len == 4 && !memcmp(bytes, "keep", len));
		}
		assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && !offer.bytes && !offer.resume);
	}
	for (unsigned i = 0; i < 4; i++)
		free((void *)data[i]);
}

static void ownership(struct fw89_release *u) {
	struct fw89_offer offer;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	put_resource("unlisted", true);
	put_resource("sunset", true);
	put_resource("sunset-local", false);
	put_resource("demo", false);
	mount_store(sizeof(flash));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
	assert(!offer.bytes && !offer.changes && !strcmp(offer.removed, "sunset"));
	unsigned prior = requests;
	assert(!sdk_release_apply(&store, u) && requests == prior);
	mount_store(sizeof(flash));
	assert(!appstore_has_package(&store, "sunset"));
	assert(appstore_has_package(&store, "unlisted") &&
	        appstore_has_package(&store, "sunset-local"));
	uint32_t len;
	const uint8_t *local = appstore_resource(&store, "demo", "personal", &len);
	assert(local && len == 4 && !memcmp(local, "keep", len));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
	assert(!offer.bytes && !offer.changes && !offer.removed[0] && !offer.resume);
}

/* The user has removed "lib". An update leaves out what isn't there and needs it, directly or
 * through others, its package whole. What is there must not lose its update without a word. */
static void removed_dependency(struct fw89_release *u) {
	static const char *const parts[][3] = {{"lib", "lib", "-"}, {"tool", "mid", "-"},
	        {"mid", "mid", "other>=2,lib>=1"}, {"top", "top", "mid"}, {"library", "library", "-"}};
	struct release *r = &u->r;
	const unsigned own = r->count, n = sizeof(parts) / sizeof(parts[0]);
	struct fw89_offer offer;
	memset(flash, 255, sizeof(flash));
	mount_store(sizeof(flash));
	for (unsigned i = 0; i < n; i++) {
		struct release_item *item = &r->items[r->count++];
		*item = (struct release_item){.low = "0",
		        .high = "-",
		        .deps = (char *)parts[i][2],
		        .root = (char *)parts[i][1],
		        .index = "",
		        .bytes = 100};
		item->part = (struct appstore_part){
		        .managed = true, .kind = APPSTORE_LIBRARY, .size = 4096, .meta = 1024};
		strcpy(item->part.name, parts[i][0]);
		strcpy(item->part.bundle, parts[i][1]);
		strcpy(item->part.version, "1");
	}
	assert(!sdk_preference("lib", true));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer));
	assert(r->items[0].install && r->items[own + n - 1].install && r->changes == 2);
	/* Once there, an update that needs "lib" stops the plan. So does one that replaces another. */
	put_resource("top", true);
	assert(fw89_release_check(u, FW89_UPDATE_APPS, &offer) == -ENOENT);
	assert(!appstore_install_resources(&store, "top", 0, NULL, NULL, NULL, NULL, 0));
	char *deps = r->items[0].deps;
	r->items[0].deps = "lib";
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && r->changes == 1);
	put_resource("old", true);
	assert(fw89_release_check(u, FW89_UPDATE_APPS, &offer) == -ENOENT);
	r->items[0].deps = deps;
	/* Installed by hand again: nothing is left out. "other" isn't in this release at all. */
	assert(!sdk_preference("lib", false));
	assert(fw89_release_check(u, FW89_UPDATE_APPS, &offer) == -ENOENT);
	r->items[own + 2].deps = "lib>=1";
	assert(!appstore_install_resources(&store, "old", 0, NULL, NULL, NULL, NULL, 0));
	assert(!fw89_release_check(u, FW89_UPDATE_APPS, &offer) && r->changes == own + n);
	r->count = own;
}

/* A 92 KiB default shares an erase block with a user-installed resource.
 * The replacement fits only after reclaiming the old default. */
static void migration(struct fw89_release *u) {
	static const char bytes[86500] = {42};
	const char *names[] = {"file"};
	const void *data[] = {bytes};
	uint32_t sizes[] = {sizeof(bytes)};
	const unsigned capacity = 3 * 65536;
	struct fw89_offer offer;
	memset(flash, 255, sizeof(flash));
	mount_store(capacity);
	store.e.managed = true;
	assert(!appstore_install_resources(&store, "old", 1, names, data, sizes, NULL, 0));
	store.e.managed = false;
	sizes[0] = 16384;
	assert(!appstore_install_resources(&store, "personal", 1, names, data, sizes, NULL, 0));
	mount_store(capacity);
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer));
	assert(u->r.reclaim && !strcmp(offer.removed, "old"));
	corrupt = requests + 1;
	corrupt_at = 40;
	assert(sdk_release_apply(&store, u) == -EBADMSG);
	mount_store(capacity);
	assert(appstore_has_package(&store, "old"));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.resume);
	assert(!sdk_release_apply(&store, u));
	mount_store(capacity);
	assert(!appstore_has_package(&store, "old") && appstore_has_package(&store, "demo"));
	uint32_t n;
	const uint8_t *p = appstore_resource(&store, "personal", "file", &n);
	assert(p && n == sizes[0] && !memcmp(bytes, p, n));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && !offer.bytes && !offer.resume);
}

int main(int argc, char **argv) {
	size_t len;
	char *body = load("plan", &len);
	struct fw89_release *u = NULL;
	struct url endpoint = {.https = true};
	body[0] ^= 1;
	assert(fw89_release_open(&u, body, len, &endpoint, "sgold", "stable", "abc1234") < 0);
	body = load("plan", &len);
	assert(!fw89_release_open(
	        &u, body, len, &endpoint, argc > 2 ? argv[2] : "sgold", "stable", "abc1234"));
	memset(flash, 255, sizeof(flash));
	inventory = &u->r;
	char *bad = load("plan", &len);
	char *key = strstr(bad, "\"id\"");
	assert(key);
	memcpy(key, "\"xx\"", 4);
	struct fw89_release *invalid = NULL;
	assert(fw89_release_open(&invalid, bad, len, &endpoint, u->r.platform, "stable", u->commit) <
	        0);
	assert(release_plan(&u->r, &store, "abc1233", RELEASE_CORE) == -ENODATA);
	body = load("exports", &len);
	body[3] ^= 1;
	assert(fw89_release_load_exports(u, body, len) == -EBADMSG);
	body = load("exports", &len);
	assert(!fw89_release_load_exports(u, body, len));
	struct fw89_offer offer;
	if (argc > 1) {
		strcpy(u->commit, u->r.commit);
		if (strcmp(u->r.platform, "sgold"))
			base = 0xa0800000u;
		assert(atoi(argv[1]) <= 16 && atoi(argv[1]) > 0);
		if (argc > 3) {
			FILE *file = fopen(argv[3], "rb");
			assert(file && fread(flash, 1, sizeof(flash), file) > 0);
			fclose(file);
		}
		mount_store((unsigned)atoi(argv[1]) << 20);
		int ret = fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer);
		if (argc > 3)
			assert(!ret && !offer.bytes && !offer.changes);
		if (!ret)
			ret = sdk_release_apply(&store, u);
		fprintf(stderr, "apply %d, %u requests, %u records, %s\n", ret, requests, store.n,
		        store.error);
		assert(!ret);
		mount_store((unsigned)atoi(argv[1]) << 20);
		assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && !offer.bytes && !offer.resume);
		for (unsigned i = 0; i < store.n; i++)
			if (store.live[i])
				assert(store.rec[i].state == APPSTORE_READY);
		fw89_release_free(u);
		return 0;
	}
	mount_store(65536);
	assert(fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) == -ENOSPC);
	assert(!requests && !store.writes);
	assert(!release_plan(&u->r, &store, "abc1233", RELEASE_CORE));
	assert(u->r.firmware && u->r.bytes == 9000 && !requests && !store.writes);
	/* A build of an older SDK, which isn't the same as apps that can't follow. */
	u->r.sdk = "0.103";
	assert(release_plan(&u->r, &store, "abc1233", RELEASE_SYSTEM) == -ESTALE);
	assert(release_plan(&u->r, &store, "abc1233", RELEASE_CORE) == -ESTALE);
	u->r.sdk = "0.104";
	blocked_by = "Game";
	assert(fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) == -EPROTO);
	assert(!strcmp(offer.blocked, "Game"));
	blocked_by = "";
	mount_store(sizeof(flash));
	assert(!release_plan(&u->r, &store, "abc1233", RELEASE_SYSTEM));
	assert(!sdk_release_apply(&store, u) && requests == 0);
	mount_store(sizeof(flash));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.resume);
	u->received = received;
	u->cached = received;
	assert(!sdk_state_load(&u->r.state));
	u->r.digest[0] ^= 1;
	assert(release_plan(&u->r, &store, u->commit, RELEASE_SYSTEM) == -EBUSY);
	u->r.digest[0] ^= 1;
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.resume);
	corrupt = 1;
	assert(sdk_release_apply(&store, u) == -EBADMSG);
	assert(verified && verified < offer.bytes);
	verified = 0;
	mount_store(sizeof(flash));
	assert(!appstore_count(&store));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.resume);
	assert(!sdk_release_apply(&store, u));
	assert(verified == offer.bytes);
	mount_store(sizeof(flash));
	assert(appstore_count(&store) == 1 && appstore_at(&store, 0)->managed);
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && !offer.bytes && !offer.resume);
	assert(requests == 2);
	char why[80];
	assert(!appstore_uninstall_package(&store, "demo", why, sizeof(why)));
	assert(!sdk_preference("old", true));
	mount_store(sizeof(flash));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && !offer.bytes);
	assert(!sdk_preference("old", false));
	assert(!fw89_release_check(u, FW89_UPDATE_SYSTEM, &offer) && offer.bytes);
	u->r.items[0].low = "0.105";
	assert(fw89_release_check(u, FW89_UPDATE_APPS, &offer) == -ENOSYS);
	u->r.items[0].low = "0";
	removed_dependency(u);
	deferred_records(u);
	staged_retry(u);
	staged(u);
	given_up(u);
	full_disk(u);
	before_writing(u);
	approval(u);
	migration(u);
	interrupted(u);
	ownership(u);
	tail_failure(u);
	replacement(u);
	fw89_release_free(u);
	return 0;
}

psa_status_t mbedtls_psa_external_get_random(
        mbedtls_psa_external_random_context_t *ctx, uint8_t *out, size_t size, size_t *length) {
	(void)ctx;
	if (getrandom(out, size, 0) != (ssize_t)size)
		return PSA_ERROR_INSUFFICIENT_ENTROPY;
	*length = size;
	return PSA_SUCCESS;
}
