/* SPDX-License-Identifier: MIT */
/*
 * The Java programs' icons, decoded, in one file (doc/java.md, "The icons are kept"): the pixels
 * and alpha of each, then a record for each, the one shown last first, then the tail. Only the
 * records stay in memory, and the pictures that aren't in the file yet. A thread writes the file
 * anew once no icon was added for a while.
 */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <platform/paths.h>
#include <safefile/safefile.h>

#include <fw89/fs.h>
#include <fw89/system/jars.h>
#include <fw89/system/usb.h>

#include "jar_icons.h"

#define MAGIC     0x43494A46u /* "FJIC" */
#define VERSION   1u
#define ICONS_MAX 96
#define SIDE_MAX  64
#ifndef QUIET_MS
#define QUIET_MS 2000
#endif
#define STEP_MS     (QUIET_MS / 20)
#define PENDING_MAX (64u * 1024u)  /* bytes in memory that don't wait for the quiet */
#define ROOM        (512u * 1024u) /* left free on the drive: "low on space" comes at 256 KiB */

struct rec {
	uint64_t path; /* a hash */
	uint32_t stamp, card;
	uint32_t sum; /* of the picture */
	uint16_t box;
	uint8_t w, h; /* 0: the program has no icon that can be shown */
};

struct tail {
	uint32_t n, bytes; /* bytes: the whole file */
	uint32_t sum;      /* of the records, n and bytes */
	uint32_t version, magic;
};

struct icon {
	struct rec r;
	uint32_t at; /* in the file, while px is NULL */
	uint32_t used;
	uint8_t *px;
};

static struct {
	pthread_mutex_t lock; /* all of this, and the file against its replacement */
	struct icon *icon;
	unsigned n;
	uint32_t clock;
	size_t pending; /* bytes of the px */
	unsigned turn;  /* counts the changes that the file doesn't have */
	bool loaded, changed, writing;
	char dir[128];
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .dir = FW89_VAR_CACHE};

static uint32_t sum(uint32_t s, const void *data, size_t n) {
	for (const uint8_t *b = data; n--; b++)
		s = (s ^ *b) * 16777619u;
	return s;
}

#define SUM_START 2166136261u

static uint64_t path_key(const char *path) {
	uint64_t h = 14695981039346656037u;
	while (*path)
		h = (h ^ (uint8_t)*path++) * 1099511628211u;
	return h;
}

static size_t picture_bytes(const struct rec *r) {
	return (size_t)r->w * r->h * 3;
}

static uint32_t table_sum(const struct rec *recs, const struct tail *t) {
	uint32_t s = sum(SUM_START, recs, t->n * sizeof(*recs));
	s = sum(s, &t->n, sizeof(t->n));
	return sum(s, &t->bytes, sizeof(t->bytes));
}

static bool read_at(int fd, uint32_t at, void *buf, size_t len) {
	for (size_t got = 0; got < len;) {
		ssize_t n = pread(fd, (uint8_t *)buf + got, len - got, (off_t)(at + got));
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	return true;
}

static void file_path(char out[160]) {
	snprintf(out, 160, "%s/java-icons.bin", g.dir);
}

/* The records of a file whose table is right, or NULL: *n of them. */
static struct rec *read_table(int fd, unsigned *n) {
	struct stat st;
	struct tail t;
	if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(t) || st.st_size > INT32_MAX)
		return NULL;
	const uint32_t size = (uint32_t)st.st_size;
	if (!read_at(fd, size - sizeof(t), &t, sizeof(t)) || t.magic != MAGIC || t.version != VERSION ||
	        t.bytes != size || !t.n || t.n > ICONS_MAX ||
	        t.n * sizeof(struct rec) > size - sizeof(t))
		return NULL;
	const uint32_t table = size - sizeof(t) - t.n * sizeof(struct rec);
	struct rec *recs = malloc(t.n * sizeof(*recs));
	if (!recs)
		return NULL;
	bool ok = read_at(fd, table, recs, t.n * sizeof(*recs)) && t.sum == table_sum(recs, &t);
	uint64_t end = 0;
	for (unsigned i = 0; ok && i < t.n; i++) {
		const struct rec *r = &recs[i];
		ok = r->box <= SIDE_MAX && r->w <= r->box && r->h <= r->box && !r->w == !r->h;
		end += picture_bytes(r);
	}
	if (!ok || end != table) {
		free(recs);
		return NULL;
	}
	*n = t.n;
	return recs;
}

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	unsigned n;
	int fd = open(path, O_RDONLY);
	struct rec *recs = fd >= 0 ? read_table(fd, &n) : NULL;
	if (fd >= 0)
		close(fd);
	free(recs);
	return recs != NULL;
}

/* --- The table, with g.lock held ------------------------------------------------------------ */

static struct icon *find(uint64_t path, unsigned box) {
	for (unsigned i = 0; i < g.n; i++)
		if (g.icon[i].r.path == path && g.icon[i].r.box == box)
			return &g.icon[i];
	return NULL;
}

static void drop(unsigned i) {
	if (g.icon[i].px)
		g.pending -= picture_bytes(&g.icon[i].r);
	free(g.icon[i].px);
	g.icon[i] = g.icon[--g.n];
}

static void clear(void) {
	while (g.n)
		drop(g.n - 1);
	free(g.icon);
	g.icon = NULL;
}

static void load(void) {
	char path[160];
	unsigned n = 0;
	if (g.loaded)
		return;
	g.loaded = true;
	file_path(path);
	int fd = safefile_open(path, complete, NULL);
	if (fd < 0)
		return;
	struct rec *recs = read_table(fd, &n);
	close(fd);
	struct icon *all = recs ? realloc(g.icon, (g.n + n) * sizeof(*all)) : NULL;
	if (!all) {
		free(recs);
		return;
	}
	g.icon = all;
	uint32_t at = 0;
	for (unsigned i = 0; i < n; i++) {
		/* What is in memory already is newer. */
		if (g.n < ICONS_MAX && !find(recs[i].path, recs[i].box))
			g.icon[g.n++] = (struct icon){.r = recs[i], .at = at, .used = n - i};
		at += (uint32_t)picture_bytes(&recs[i]);
	}
	g.clock = g.clock > n ? g.clock : n;
	free(recs);
}

/* Another file than the table is of, or a damaged one: it is made anew. */
static void file_wrong(bool there) {
	char path[160];
	for (unsigned i = g.n; i-- > 0;)
		if (!g.icon[i].px)
			drop(i);
	file_path(path);
	if (there)
		unlink(path);
	else
		g.loaded = false; /* a replacement that was cut has one to finish */
}

/* --- The file ------------------------------------------------------------------------------- */

static int newest_first(const void *a, const void *b) {
	const struct icon *x = a, *y = b;
	return x->used < y->used ? 1 : x->used > y->used ? -1 : 0;
}

/* The table as it is now, the icon shown last first. */
static struct icon *snapshot(unsigned *n) {
	pthread_mutex_lock(&g.lock);
	*n = g.n;
	struct icon *all = malloc((g.n + 1) * sizeof(*all));
	if (all && g.n)
		memcpy(all, g.icon, g.n * sizeof(*all));
	pthread_mutex_unlock(&g.lock);
	if (all)
		qsort(all, *n, sizeof(*all), newest_first);
	return all;
}

static bool room_for(const struct icon *all, unsigned n) {
	uint64_t avail = 0, total, unit, want = ROOM;
	struct fw89_usb usb;
	fw89_usb_get(&usb);
	if (usb.phase != FW89_USB_OFF && usb.phase != FW89_USB_DISCONNECTED)
		return false;
	for (unsigned i = 0; i < n; i++)
		want += picture_bytes(&all[i].r) + sizeof(struct rec);
	return fw89_fs_space(g.dir, &avail, &total, &unit) && avail >= want;
}

/* The picture of r into buf, from memory or the old file. */
static bool picture(const struct icon *ic, int old, uint8_t *buf) {
	const size_t bytes = picture_bytes(&ic->r);
	bool there = false;
	if (ic->px) {
		pthread_mutex_lock(&g.lock);
		const struct icon *now = find(ic->r.path, ic->r.box);
		if (now && now->px && !memcmp(&now->r, &ic->r, sizeof(now->r))) {
			memcpy(buf, now->px, bytes);
			there = true;
		}
		pthread_mutex_unlock(&g.lock);
	} else {
		there = old >= 0 && read_at(old, ic->at, buf, bytes);
	}
	return there && sum(SUM_START, buf, bytes) == ic->r.sum;
}

/* The table of the file that was just written: all[] has what is in it. With g.lock held. */
static void adopt(const struct icon *all, unsigned n) {
	for (unsigned i = g.n; i-- > 0;) {
		struct icon *ic = &g.icon[i];
		unsigned k = 0;
		while (k < n && memcmp(&all[k].r, &ic->r, sizeof(ic->r)))
			k++;
		if (k < n) {
			if (ic->px)
				g.pending -= picture_bytes(&ic->r);
			free(ic->px);
			ic->px = NULL;
			ic->at = all[k].at;
		} else if (!ic->px && picture_bytes(&ic->r)) {
			drop(i);
		}
	}
}

static int write_file(struct icon *all, unsigned *count, uint32_t *bytes) {
	char path[160];
	struct safefile f;
	unsigned n = 0;
	uint32_t at = 0;
	file_path(path);
	safefile_mkdirs(g.dir);
	uint8_t *buf = malloc(SIDE_MAX * SIDE_MAX * 3);
	struct rec *recs = malloc((*count + 1) * sizeof(*recs));
	int err = buf && recs ? safefile_begin(&f, path) : -ENOMEM;
	if (err) {
		free(buf);
		free(recs);
		return err;
	}
	int old = open(path, O_RDONLY);
	for (unsigned i = 0; i < *count && !f.err; i++) {
		struct icon ic = all[i];
		const size_t size = picture_bytes(&ic.r);
		if (size && !picture(&ic, old, buf))
			continue;
		if (size)
			safefile_write(&f, buf, size);
		recs[n] = ic.r;
		ic.at = at;
		all[n++] = ic;
		at += (uint32_t)size;
	}
	if (old >= 0)
		close(old);
	free(buf);
	struct tail t = {.n = n,
	        .bytes = (uint32_t)(at + n * sizeof(*recs) + sizeof(t)),
	        .version = VERSION,
	        .magic = MAGIC};
	t.sum = table_sum(recs, &t);
	safefile_write(&f, recs, n * sizeof(*recs));
	safefile_write(&f, &t, sizeof(t));
	free(recs);
	if (!f.err)
		fsync(f.fd); /* not while the UI waits for the lock */
	pthread_mutex_lock(&g.lock);
	err = safefile_commit(&f);
	if (!err)
		adopt(all, n);
	pthread_mutex_unlock(&g.lock);
	*count = n;
	*bytes = t.bytes;
	return err;
}

static void save(void) {
	char path[160];
	struct timespec from, to;
	unsigned n;
	uint32_t bytes = 0;
	int err = -ENOMEM;
	clock_gettime(CLOCK_MONOTONIC, &from);
	struct icon *all = snapshot(&n);
	if (all && !n) {
		file_path(path);
		pthread_mutex_lock(&g.lock);
		err = unlink(path) && errno != ENOENT ? -errno : 0;
		pthread_mutex_unlock(&g.lock);
	} else if (all) {
		err = room_for(all, n) ? write_file(all, &n, &bytes) : -ENOSPC;
	}
	free(all);
	if (err) { /* they are decoded again when they are next shown */
		pthread_mutex_lock(&g.lock);
		for (unsigned i = g.n; i-- > 0;)
			if (g.icon[i].px)
				drop(i);
		pthread_mutex_unlock(&g.lock);
	}
	clock_gettime(CLOCK_MONOTONIC, &to);
#if FW89_DIAGNOSTICS
	printf("jars: icons kept: %u, %lu bytes, %ld ms (%d)\n", n, (unsigned long)bytes,
	        (long)(to.tv_sec - from.tv_sec) * 1000 + (to.tv_nsec - from.tv_nsec) / 1000000, err);
#endif
}

static void *run(void *arg) {
	(void)arg;
	pthread_mutex_lock(&g.lock);
	while (g.changed) {
		unsigned seen = g.turn;
		for (unsigned t = 0; t < QUIET_MS && g.pending < PENDING_MAX; t += STEP_MS) {
			pthread_mutex_unlock(&g.lock);
			usleep(STEP_MS * 1000);
			pthread_mutex_lock(&g.lock);
			if (seen != g.turn) {
				seen = g.turn;
				t = 0;
			}
		}
		g.changed = false;
		pthread_mutex_unlock(&g.lock);
		save();
		pthread_mutex_lock(&g.lock);
	}
	g.writing = false;
	pthread_mutex_unlock(&g.lock);
	return NULL;
}

/* With g.lock held: the file is to be written. */
static void changed(void) {
	g.changed = true;
	g.turn++;
	if (!g.writing)
		g.writing = jars_thread(run);
}

/* --- What the others call ------------------------------------------------------------------- */

void jar_icons_load(void) {
	pthread_mutex_lock(&g.lock);
	load();
	pthread_mutex_unlock(&g.lock);
}

int jar_icons_get(
        const char *path, uint32_t stamp, unsigned box, uint16_t **px, uint16_t *w, uint16_t *h) {
	char file[160];
	int err = -ENOENT;
	*px = NULL;
	pthread_mutex_lock(&g.lock);
	load();
	struct icon *ic = find(path_key(path), box);
	if (ic && (!stamp || ic->r.stamp == stamp)) {
		const size_t bytes = picture_bytes(&ic->r);
		uint8_t *out = bytes ? malloc(bytes) : NULL;
		*w = ic->r.w;
		*h = ic->r.h;
		err = bytes && !out ? -ENOMEM : 0;
		if (out && ic->px) {
			memcpy(out, ic->px, bytes);
		} else if (out) {
			file_path(file);
			int fd = open(file, O_RDONLY);
			if (!read_at(fd, ic->at, out, bytes) || sum(SUM_START, out, bytes) != ic->r.sum) {
				file_wrong(fd >= 0);
				free(out);
				out = NULL;
				err = -ENOENT;
			}
			if (fd >= 0)
				close(fd);
		}
		if (!err)
			ic->used = ++g.clock;
		*px = (uint16_t *)out;
	}
	pthread_mutex_unlock(&g.lock);
	return err;
}

/* The jar has no icon, or one that can't be shown, for as long as it is the same file. */
static bool lasting(int err) {
	return err == -ENOENT || err == -EINVAL || err == -EBADMSG || err == -ENOTSUP || err == -EFBIG;
}

static void keep(const struct rec *r, const uint16_t *px) {
	const size_t bytes = picture_bytes(r);
	uint8_t *copy = bytes ? malloc(bytes) : NULL;
	if (bytes && !copy)
		return;
	if (bytes)
		memcpy(copy, px, bytes);
	pthread_mutex_lock(&g.lock);
	load();
	struct icon *ic = find(r->path, r->box);
	if (ic)
		drop((unsigned)(ic - g.icon));
	if (g.n == ICONS_MAX) {
		unsigned old = 0;
		for (unsigned i = 1; i < g.n; i++)
			if (g.icon[i].used < g.icon[old].used)
				old = i;
		drop(old);
	}
	struct icon *all = realloc(g.icon, (g.n + 1) * sizeof(*all));
	if (all) {
		g.icon = all;
		g.icon[g.n++] = (struct icon){.r = *r, .used = ++g.clock, .px = copy};
		g.pending += bytes;
		changed();
	} else {
		free(copy);
	}
	pthread_mutex_unlock(&g.lock);
}

int jar_icons_read(const char *path, unsigned box, uint16_t **px, uint16_t *w, uint16_t *h) {
	char jad[FW89_JAVA_PATH_MAX + 1];
	uint32_t before, after;
	bool lately;
	struct rec r = {.path = path_key(path), .card = jars_drive(path), .box = (uint16_t)box};
	const bool there = jar_stamp(path, &before, NULL);
	*w = *h = 0;
	jar_jad(path, jad, sizeof(jad));
	int err = jar_icon(path, jad, box, px, w, h);
	if (!there || !jar_stamp(path, &after, &lately) || after != before || lately ||
	        (err && !lasting(err)) || box > SIDE_MAX || *w > box || *h > box)
		return err;
	r.stamp = before;
	r.w = err ? 0 : (uint8_t)*w;
	r.h = err ? 0 : (uint8_t)*h;
	r.sum = err ? 0 : sum(SUM_START, *px, picture_bytes(&r));
	keep(&r, *px);
	return err;
}

void jar_icons_prune(uint32_t card, const char *(*path)(const void *ctx, unsigned i),
        const void *ctx, unsigned n) {
	bool there[ICONS_MAX] = {false};
	pthread_mutex_lock(&g.lock);
	load();
	for (unsigned k = 0; k < n && g.n; k++) {
		const uint64_t key = path_key(path(ctx, k));
		for (unsigned i = 0; i < g.n; i++)
			there[i] |= g.icon[i].r.path == key;
	}
	unsigned gone = 0;
	for (unsigned i = g.n; i-- > 0;)
		if (!there[i] && g.icon[i].r.card == card) {
			drop(i); /* the last one takes its place: it was looked at already */
			gone++;
		}
	if (gone)
		changed();
	pthread_mutex_unlock(&g.lock);
}

void jar_icons_dir(const char *dir) {
	pthread_mutex_lock(&g.lock);
	snprintf(g.dir, sizeof(g.dir), "%s", dir);
	clear();
	g.loaded = g.changed = false;
	g.clock = 0;
	pthread_mutex_unlock(&g.lock);
}

bool jar_icons_wait(unsigned ms) {
	for (unsigned t = 0;; t += 10) {
		pthread_mutex_lock(&g.lock);
		bool busy = g.writing;
		pthread_mutex_unlock(&g.lock);
		if (!busy || t >= ms)
			return !busy;
		usleep(10 * 1000);
	}
}
