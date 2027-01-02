/* SPDX-License-Identifier: MIT */
/*
 * The list of Java programs (fw89/system/jars.h), kept in files (doc/java.md, "The programs on the
 * phone"). A part of it, the phone's or the card's, is one block of memory that never changes: the
 * thread makes a new one, and the old one goes with its last user. The file is that block.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <path/changed.h>
#include <path/path.h>
#include <platform/paths.h>
#include <safefile/safefile.h>

#include <fw89/fs.h>
#include <fw89/system/jars.h>

#include "bus/bus.h"
#include "jar_icons.h"
#include "jars_lock.h"
#include "sdk_port.h"

#define MAGIC      0x53524A46u /* "FJRS" */
#define VERSION    1u
#define FILE_LIMIT (JARS_MAX * (sizeof(struct rec) + FW89_JAVA_PATH_MAX + JAR_TITLE_MAX + 32u))
#define STACK_SIZE (16 * 1024) /* sieffs writes: 7.7 KB seen on a phone */
#define PRIORITY   20          /* SCHED_FIFO: below everything that anyone waits for */
#define TIME_SET   946684800   /* 2000: a file from before was written with the clock not set */
#define TIME_STEP  4           /* seconds: twice what the file systems round times to */
#define NAMES      16          /* manifests read before the list shows their names; then twice as many */

enum {
	PHONE,
	CARD,
	PARTS
};

struct rec {
	uint32_t size, mtime, jad_size, jad_mtime; /* the .jad's are 0 without one */
	uint32_t
	        text; /* in the text: path, title ("": the file's name) and main class, each with NUL */
	uint8_t kind, folder;
	uint8_t unsure; /* its .jad may change again with the same size and time: always read */
	uint8_t named;  /* the manifest was read for the title, which the .jad doesn't have */
};

struct head {
	uint32_t magic, version, sum; /* sum: of all that follows it */
	uint32_t bytes;               /* with the head */
	uint32_t card;                /* the card's id */
	uint32_t n;
};

struct jars_part {
	unsigned users; /* under g.lock */
	struct head h;  /* the file: the head, the records by path, the text */
	struct rec rec[];
};

static struct {
	struct jars_lock lock, file;
	const struct jars_part *part[PARTS]; /* NULL: never read */
	bool loaded[PARTS];                  /* its file was tried */
	bool unsaved[PARTS];
	bool card;
	uint32_t card_id;
	uint32_t generation;
	bool busy, again; /* the thread runs; the folders are to be read once more */
	bool folder;      /* and a card without programs gets the folder for them */
	char root[PARTS][128], cache[128], dir[FW89_JAVA_PATH_MAX + 1];
	/* Counts what makes a walk of that part useless while it goes on. */
	atomic_uint turn[PARTS];
} g = {.lock = JARS_LOCK_INITIALIZER,
        .file = JARS_LOCK_INITIALIZER,
        .root = {FW89_FOLDER_PHONE, FW89_FOLDER_CARD},
        .cache = FW89_VAR_CACHE};

/* --- A part --------------------------------------------------------------------------------- */

static const char *text_of(const struct jars_part *p, unsigned i) {
	return (const char *)&p->rec[p->h.n] + p->rec[i].text;
}

static const char *title_of(const struct jars_part *p, unsigned i) {
	const char *path = text_of(p, i);
	return path + strlen(path) + 1;
}

static uint32_t sum(const struct head *h) {
	const uint8_t *b = (const uint8_t *)&h->bytes, *end = (const uint8_t *)h + h->bytes;
	uint32_t s = 2166136261u;
	while (b < end)
		s = (s ^ *b++) * 16777619u;
	return s;
}

static bool part_valid(const struct jars_part *p, size_t bytes) {
	const struct head *h = &p->h;
	if (bytes < sizeof(*h) || h->magic != MAGIC || h->version != VERSION || h->bytes != bytes ||
	        h->n > JARS_MAX || h->n * sizeof(struct rec) > bytes - sizeof(*h) || h->sum != sum(h))
		return false;
	size_t len = bytes - sizeof(*h) - h->n * sizeof(struct rec);
	const char *text = (const char *)&p->rec[h->n];
	if (h->n && (!len || text[len - 1]))
		return false;
	for (unsigned i = 0; i < h->n; i++) {
		size_t at = p->rec[i].text;
		for (unsigned k = 0; k < 3; k++) {
			if (at >= len)
				return false;
			at += strlen(text + at) + 1;
		}
		if (text[p->rec[i].text] != '/')
			return false;
	}
	return true;
}

/* With g.lock held. */
static void unuse(const struct jars_part *p) {
	struct jars_part *mine = (struct jars_part *)p;
	if (mine && --mine->users == 0)
		free(mine);
}

static const struct jars_part *use(const struct jars_part *p) {
	((struct jars_part *)p)->users++;
	return p;
}

/* With g.lock held: the part is p from now on. */
static void set_part(unsigned which, const struct jars_part *p) {
	unuse(g.part[which]);
	g.part[which] = p;
	g.generation++;
}

/* --- Its file ------------------------------------------------------------------------------- */

static void file_path(unsigned which, char *out, size_t len) {
	snprintf(out, len, "%s/%s", g.cache, which == CARD ? "java-card.idx" : "java.idx");
}

static struct jars_part *read_part(int fd) {
	struct stat st;
	struct jars_part *p = NULL;
	if (fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(struct head) &&
	        st.st_size <= (off_t)FILE_LIMIT)
		p = malloc(sizeof(*p) + (size_t)st.st_size);
	size_t size = p ? (size_t)st.st_size : 0, got = 0;
	ssize_t n;
	while (got < size && (n = read(fd, (uint8_t *)&p->h + got, size - got)) > 0)
		got += (size_t)n;
	if (p && got == size && part_valid(p, size)) {
		p->users = 1;
		return p;
	}
	free(p);
	return NULL;
}

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	int fd = open(path, O_RDONLY);
	struct jars_part *p = fd >= 0 ? read_part(fd) : NULL;
	if (fd >= 0)
		close(fd);
	free(p);
	return p != NULL;
}

/* The parts that are there from their files, before anyone needs them. */
static void load(void) {
	jar_icons_load();
	jars_lock(&g.file);
	for (unsigned which = 0; which < PARTS; which++) {
		char path[160];
		jars_lock(&g.lock);
		bool wanted = !g.loaded[which] && !g.dir[0] && (which == PHONE || g.card);
		uint32_t card = which == CARD ? g.card_id : 0;
		unsigned turn = atomic_load(&g.turn[which]);
		jars_unlock(&g.lock);
		if (!wanted)
			continue;
		file_path(which, path, sizeof(path));
		int fd = safefile_open(path, complete, NULL);
		struct jars_part *p = fd >= 0 ? read_part(fd) : NULL;
		if (fd >= 0)
			close(fd);
		if (p && p->h.card != card) {
			free(p);
			p = NULL;
		}
		jars_lock(&g.lock);
		if (turn != atomic_load(&g.turn[which])) {
			free(p);
		} else {
			g.loaded[which] = true;
			if (p)
				set_part(which, p);
		}
		jars_unlock(&g.lock);
	}
	jars_unlock(&g.file);
}

static void save(unsigned which) {
	char path[160];
	jars_lock(&g.file);
	jars_lock(&g.lock);
	const struct jars_part *p =
	        g.unsaved[which] && g.part[which] && !g.dir[0] ? use(g.part[which]) : NULL;
	jars_unlock(&g.lock);
	if (p) {
		file_path(which, path, sizeof(path));
		safefile_mkdirs(g.cache);
		int err = safefile_replace(path, &p->h, p->h.bytes);
		jars_lock(&g.lock);
		if (!err && g.part[which] == p)
			g.unsaved[which] = false;
		unuse(p);
		jars_unlock(&g.lock);
	}
	jars_unlock(&g.file);
}

/* --- Reading the folders -------------------------------------------------------------------- */

struct reading {
	const atomic_uint *turn;
	unsigned as_of;
	unsigned described; /* whose .jad was read */
	struct rec *rec;    /* rec.text is in text */
	unsigned n, room;
	char *text;
	size_t len, cap;
};

static int put_text(struct reading *r, const char *s) {
	size_t n = strlen(s) + 1;
	if (r->len + n > r->cap) {
		size_t cap = (r->cap ? 2 * r->cap : 1024) + n;
		char *more = realloc(r->text, cap);
		if (!more)
			return -ENOMEM;
		r->text = more;
		r->cap = cap;
	}
	memcpy(r->text + r->len, s, n);
	r->len += n;
	return 0;
}

static struct rec *put_rec(struct reading *r) {
	if (r->n == r->room) {
		unsigned room = r->room ? 2 * r->room : 32;
		struct rec *more = realloc(r->rec, room * sizeof(*more));
		if (!more)
			return NULL;
		r->rec = more;
		r->room = room;
	}
	struct rec *e = &r->rec[r->n++];
	memset(e, 0, sizeof(*e));
	e->text = (uint32_t)r->len;
	return e;
}

static uint32_t stamp_of(const struct rec *e) {
	const uint32_t of[] = {e->size, e->mtime, e->jad_size, e->jad_mtime};
	uint32_t s = 2166136261u;
	for (unsigned k = 0; k < 4; k++)
		s = (s ^ of[k]) * 16777619u;
	return s;
}

/* What the walk notes of the jar and its .jad: 0, or -errno (-ENOENT without the jar). */
static int note_files(const char *path, struct rec *e) {
	struct stat st;
	char jad[FW89_JAVA_PATH_MAX + 1];
	if (stat(path, &st) != 0)
		return -errno;
	e->size = (uint32_t)st.st_size;
	e->mtime = (uint32_t)st.st_mtime;
	jar_jad(path, jad, sizeof(jad));
	if (stat(jad, &st) == 0) {
		e->jad_size = (uint32_t)st.st_size;
		e->jad_mtime = (uint32_t)st.st_mtime;
	} else if (errno != ENOENT) {
		return -errno;
	}
	return 0;
}

static int found(void *ctx, const char *path, bool folder) {
	struct reading *r = ctx;
	struct rec files = {.folder = folder};
	if (atomic_load(r->turn) != r->as_of)
		return -ECANCELED;
	if (r->n == JARS_MAX || !jar_runs(path))
		return 0;
	int err = note_files(path, &files);
	if (err)
		return err == -ENOENT ? 0 : err;
	struct rec *e = put_rec(r);
	if (!e)
		return -ENOMEM;
	files.text = e->text;
	*e = files;
	return put_text(r, path);
}

static const char *sorting; /* the text of the records in qsort(): the thread's */

static int by_path(const void *a, const void *b) {
	const struct rec *x = a, *y = b;
	return strcmp(sorting + x->text, sorting + y->text);
}

static bool same_files(const struct rec *a, const struct rec *b) {
	return a->size == b->size && a->mtime == b->mtime && a->jad_size == b->jad_size &&
	       a->jad_mtime == b->jad_mtime;
}

static bool settled(uint32_t mtime, time_t now) {
	return (time_t)mtime >= TIME_SET && (time_t)mtime < now - TIME_STEP;
}

/* The part of what was found, by path: what old says of the same files, else what their .jad does,
   and the titles of up to that many more manifests. 0 or a negative errno. */
static int describe(struct reading *r, const struct jars_part *old, uint32_t card, unsigned names,
        struct jars_part **out) {
	struct reading made = {0};
	int err = 0;
	unsigned k = 0;
	for (unsigned i = 0; i < r->n && !err; i++) {
		const char *path = r->text + r->rec[i].text;
		int d = -1;
		while (old && k < old->h.n && (d = strcmp(text_of(old, k), path)) < 0)
			k++;
		if (atomic_load(r->turn) != r->as_of) {
			err = -ECANCELED;
			break;
		}
		struct rec *e = put_rec(&made);
		if (!e) {
			err = -ENOMEM;
			break;
		}
		const uint32_t text = e->text;
		*e = r->rec[i];
		e->text = text;
		struct java_jar j;
		struct jar_info info;
		const char *title = "", *main = "";
		const struct rec *was =
		        old && k < old->h.n && d == 0 && same_files(&old->rec[k], e) ? &old->rec[k] : NULL;
		if (was) {
			title = title_of(old, k);
			main = title + strlen(title) + 1;
			e->kind = was->kind;
			e->unsure = was->unsure;
			e->named = was->named;
		}
		if (!was || (was->unsure && !names)) {
			time_t now = time(NULL);
			jar_describe(&j, path, NULL);
			r->described++;
			e->kind = j.kind;
			e->unsure = j.unread || !settled(e->mtime, now) ||
			            ((e->jad_size || e->jad_mtime) && !settled(e->jad_mtime, now));
			e->named &= !j.titled;
			if (!e->named)
				title = j.titled ? j.title : "";
			main = j.main;
		}
		if (names && !title[0] && !e->named) {
			names--;
			err = jar_info(path, NULL, &info) == -ENOMEM ? -ENOMEM : 0;
			e->named = true;
			title = info.name;
		}
		err = err ? err : put_text(&made, path);
		err = err ? err : put_text(&made, title);
		err = err ? err : put_text(&made, main);
	}
	size_t recs = made.n * sizeof(struct rec), bytes = sizeof(struct head) + recs + made.len;
	struct jars_part *p = err ? NULL : malloc(sizeof(*p) + recs + made.len);
	if (p) {
		p->users = 1;
		p->h = (struct head){.magic = MAGIC,
		        .version = VERSION,
		        .bytes = (uint32_t)bytes,
		        .card = card,
		        .n = made.n};
		if (made.n) {
			memcpy(p->rec, made.rec, recs);
			memcpy(&p->rec[made.n], made.text, made.len);
		}
		p->h.sum = sum(&p->h);
	}
	free(made.rec);
	free(made.text);
	*out = p;
	return err ? err : p ? 0 : -ENOMEM;
}

/* Nothing differs that anyone sees. */
static bool same_list(const struct jars_part *a, const struct jars_part *b) {
	if (a->h.n != b->h.n || a->h.bytes != b->h.bytes || a->h.card != b->h.card)
		return false;
	for (unsigned i = 0; i < a->h.n; i++)
		if (!same_files(&a->rec[i], &b->rec[i]) || a->rec[i].kind != b->rec[i].kind ||
		        a->rec[i].folder != b->rec[i].folder || a->rec[i].text != b->rec[i].text)
			return false;
	return !a->h.n || !memcmp(&a->rec[a->h.n], &b->rec[b->h.n],
	                          a->h.bytes - sizeof(struct head) - a->h.n * sizeof(struct rec));
}

static const char *path_of(const void *part, unsigned i) {
	return text_of(part, i);
}

/* The place Java names for games, on a card without any (the phone's is javad's). */
static void make_folder(const char *root) {
	char path[FW89_JAVA_PATH_MAX + sizeof(FW89_JAVA_FOLDER) + 2];
	struct dirent *e;
	bool there = false;
	DIR *d = opendir(root);
	if (!d)
		return;
	while (!there && (e = readdir(d)) != NULL)
		there = strcasecmp(e->d_name, FW89_JAVA_FOLDER) == 0;
	closedir(d);
	snprintf(path, sizeof(path), "%s/%s", root, FW89_JAVA_FOLDER);
	if (!there)
		mkdir(path, 0755);
}

/* P, unless what was read is out of date, in the place of old: whether the list is another one now.
   With g.lock held. */
static bool replace(unsigned which, const struct jars_part *old, struct jars_part *p, unsigned as_of) {
	if (atomic_load(&g.turn[which]) != as_of || (old && p->h.sum == old->h.sum)) {
		unuse(p);
		return false;
	}
	const bool changed = !old || !same_list(old, p);
	g.unsaved[which] = true;
	set_part(which, p);
	g.generation -= !changed;
	return changed;
}

/* Whether the list is another one now. */
static bool check(unsigned which, bool folder) {
	struct reading r = {.turn = &g.turn[which]};
	struct timespec from, to;
	clock_gettime(CLOCK_MONOTONIC, &from);
	char root[FW89_JAVA_PATH_MAX + 1];
	jars_lock(&g.lock);
	r.as_of = atomic_load(r.turn);
	const bool there = which == PHONE || (g.card && !g.dir[0]), whole = g.dir[0] != 0;
	const uint32_t card = which == CARD ? g.card_id : 0;
	snprintf(root, sizeof(root), "%s", whole ? g.dir : g.root[which]);
	const struct jars_part *old = there && g.part[which] ? use(g.part[which]) : NULL;
	jars_unlock(&g.lock);
	if (!there)
		return false;
	int err = jars_walk(root, whole, found, &r);
	struct jars_part *p = NULL;
	if (!err) {
		sorting = r.text;
		if (r.n)
			qsort(r.rec, r.n, sizeof(r.rec[0]), by_path);
		err = describe(&r, old, card, 0, &p);
	}
	free(r.rec);
	free(r.text);
	if (folder && which == CARD && p && !p->h.n)
		make_folder(root);
	if (p && !whole && atomic_load(r.turn) == r.as_of)
		jar_icons_prune(which == CARD ? JAR_ICONS_CARD(card) : 0, path_of, p, p->h.n);
	jars_lock(&g.lock);
	bool changed = false;
	if (p) {
		changed = replace(which, old, p, r.as_of);
	} else if (!old && atomic_load(r.turn) == r.as_of) {
		/* A folder that can't be read has no programs, rather than keeping Apps waiting; the next
		   check tries again. */
		p = calloc(1, sizeof(*p));
		if (p) {
			p->users = 1;
			p->h.card = card;
			p->h.bytes = sizeof(struct head);
			set_part(which, p);
			changed = true;
		}
	}
	unuse(old);
	jars_unlock(&g.lock);
	clock_gettime(CLOCK_MONOTONIC, &to);
	if (err && err != -ECANCELED)
		printf("jars: %s not read (%d)\n", root, err);
#if FW89_DIAGNOSTICS
	printf("jars: %s %u programs, %u read, %ld ms%s\n", root, r.n, r.described,
	        (long)(to.tv_sec - from.tv_sec) * 1000 + (to.tv_nsec - from.tv_nsec) / 1000000,
	        changed ? ", changed" : "");
#endif
	return changed;
}

/* --- The thread ----------------------------------------------------------------------------- */

static void tell(void) {
	struct bus *bus = sdk_port_bus();
	if (bus)
		bus_publish(bus, BUS_TOPIC_JAVA, JAVA_EVT_PROGRAMS, NULL, 0);
}

/* Most programs have their name only in the manifest, which takes the jar's directory to read. The
   list shows their files' names until then. False: no more are wanted now. */
static bool name_some(unsigned which, unsigned names) {
	struct reading r = {.turn = &g.turn[which]};
	struct jars_part *p = NULL;
	unsigned i = 0;
	jars_lock(&g.lock);
	r.as_of = atomic_load(r.turn);
	const struct jars_part *old = !g.again && g.part[which] ? use(g.part[which]) : NULL;
	jars_unlock(&g.lock);
	if (!old)
		return false;
	while (i < old->h.n && (old->rec[i].named || title_of(old, i)[0]))
		i++;
	if (i < old->h.n) {
		r.rec = (struct rec *)old->rec;
		r.n = old->h.n;
		r.text = (char *)&old->rec[old->h.n];
		describe(&r, old, old->h.card, names, &p);
	}
	jars_lock(&g.lock);
	const bool read = p, changed = p && replace(which, old, p, r.as_of);
	unuse(old);
	jars_unlock(&g.lock);
	if (changed)
		tell();
	return read;
}

static void *run(void *arg) {
	(void)arg;
	for (;;) {
		jars_lock(&g.lock);
		const bool on = g.again, folder = g.folder;
		g.again = g.folder = false;
		g.busy = on;
		uint32_t before = g.generation;
		jars_unlock(&g.lock);
		if (!on)
			return NULL;
		load();
		jars_lock(&g.lock);
		bool loaded = g.generation != before;
		jars_unlock(&g.lock);
		if (loaded)
			tell();
		for (unsigned which = 0; which < PARTS; which++) {
			if (check(which, folder))
				tell();
			save(which);
		}
		for (unsigned which = 0; which < PARTS; which++) {
			for (unsigned names = NAMES; name_some(which, names); names *= 2)
				;
			save(which);
		}
	}
}

bool jars_thread(void *(*fn)(void *)) {
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
#ifdef __NuttX__
	const struct sched_param low = {.sched_priority = PRIORITY};
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &low);
#endif
	bool started = pthread_create(&thread, &attr, fn, NULL) == 0;
	pthread_attr_destroy(&attr);
	return started;
}

void jars_check(void) {
	path_on_changed(jars_changed);
	jars_lock(&g.lock);
	g.again = true;
	if (!g.busy)
		g.busy = jars_thread(run);
	jars_unlock(&g.lock);
}

void jars_open(void) {
	jars_lock(&g.lock);
	g.folder = true;
	jars_unlock(&g.lock);
	jars_check();
}

/* --- What the apps and services call --------------------------------------------------------- */

/* With g.lock held. */
static bool known(void) {
	return g.part[PHONE] && (g.part[CARD] || !g.card || g.dir[0]);
}

bool jars_get(struct jars *l) {
	jars_lock(&g.lock);
	bool ready = known();
	jars_unlock(&g.lock);
	if (!ready)
		load();
	jars_lock(&g.lock);
	ready = known();
	if (ready) {
		for (unsigned i = 0; i < PARTS; i++)
			unuse(l->part[i]);
		l->part[PHONE] = use(g.part[PHONE]);
		l->part[CARD] = g.part[CARD] ? use(g.part[CARD]) : NULL;
		l->n = l->part[PHONE]->h.n + (l->part[CARD] ? l->part[CARD]->h.n : 0);
		l->generation = g.generation;
	}
	jars_unlock(&g.lock);
	return ready;
}

void jars_put(struct jars *l) {
	jars_lock(&g.lock);
	for (unsigned i = 0; i < PARTS; i++)
		unuse(l->part[i]);
	jars_unlock(&g.lock);
	memset(l, 0, sizeof(*l));
}

bool jars_newer(const struct jars *l) {
	jars_lock(&g.lock);
	bool newer = known() && (!l->part[PHONE] || l->generation != g.generation);
	jars_unlock(&g.lock);
	return newer;
}

static const struct jars_part *part_at(const struct jars *l, unsigned *i) {
	const unsigned phone = l->part[PHONE]->h.n;
	if (*i < phone)
		return l->part[PHONE];
	*i -= phone;
	return l->part[CARD];
}

const char *jars_path(const struct jars *l, unsigned i) {
	const struct jars_part *p = part_at(l, &i);
	return text_of(p, i);
}

const char *jars_title(const struct jars *l, unsigned i, char name[FW89_JAVA_NAME_MAX + 1]) {
	const char *path = jars_path(l, i), *title = path + strlen(path) + 1;
	const char *file = strrchr(path, '/') + 1;
	snprintf(name, FW89_JAVA_NAME_MAX + 1, "%.*s", (int)strlen(file) - 4, file);
	return title[0] ? title : name;
}

void jars_at(const struct jars *l, unsigned i, struct java_jar *out) {
	const char *title = jars_title(l, i, out->name);
	if (title != out->title)
		snprintf(out->title, sizeof(out->title), "%s", title);
	const struct jars_part *p = part_at(l, &i);
	const char *s = text_of(p, i);
	const struct rec *e = &p->rec[i];
	snprintf(out->path, sizeof(out->path), "%s", s);
	s += strlen(s) + 1;
	snprintf(out->main, sizeof(out->main), "%s", s + strlen(s) + 1);
	out->kind = e->kind;
	out->folder = e->folder;
	out->stamp = stamp_of(e);
}

static bool just_written(uint32_t mtime, time_t now) {
	return (time_t)mtime >= now - TIME_STEP && (time_t)mtime <= now + TIME_STEP;
}

bool jar_stamp(const char *path, uint32_t *stamp, bool *lately) {
	struct rec e = {0};
	if (note_files(path, &e))
		return false;
	*stamp = stamp_of(&e);
	if (lately) {
		time_t now = time(NULL);
		*lately = just_written(e.mtime, now) || just_written(e.jad_mtime, now);
	}
	return true;
}

uint32_t jars_drive(const char *path) {
	jars_lock(&g.lock);
	uint32_t card = path_is_within(path, g.root[CARD]) ? JAR_ICONS_CARD(g.card_id) : 0;
	jars_unlock(&g.lock);
	return card;
}

void jars_changed(const char *path) {
	static const char *const names[] = {FW89_JAVA_FOLDER, "Games", "Applications"};
	for (unsigned which = 0; which < PARTS; which++)
		for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
			char dir[160];
			snprintf(dir, sizeof(dir), "%s/%s", g.root[which], names[i]);
			if (path_is_within(path, dir) || path_is_within(dir, path)) {
				jars_check();
				return;
			}
		}
}

void jars_gone(const char *path) {
	jars_lock(&g.lock);
	for (unsigned which = 0; which < PARTS; which++) {
		const struct jars_part *old = g.part[which];
		for (unsigned i = 0; old && i < old->h.n; i++) {
			if (strcmp(text_of(old, i), path))
				continue;
			/* Without its record; the text stays until the thread makes the part anew. */
			const size_t size = old->h.bytes - sizeof(struct rec);
			struct jars_part *p = malloc(sizeof(*p) + size - sizeof(struct head));
			if (!p)
				break;
			const uint8_t *end = (const uint8_t *)&old->h + old->h.bytes;
			p->users = 1;
			p->h = old->h;
			p->h.n--;
			p->h.bytes = (uint32_t)size;
			memcpy(p->rec, old->rec, i * sizeof(struct rec));
			memcpy(&p->rec[i], &old->rec[i + 1], (size_t)(end - (const uint8_t *)&old->rec[i + 1]));
			p->h.sum = sum(&p->h);
			atomic_fetch_add(&g.turn[which], 1);
			g.unsaved[which] = true;
			set_part(which, p);
			break;
		}
	}
	jars_unlock(&g.lock);
	jars_check();
}

void jars_card(bool in, uint32_t id) {
	jars_lock(&g.lock);
	if (in != g.card || (in && id != g.card_id)) {
		atomic_fetch_add(&g.turn[CARD], 1);
		g.card = in;
		g.card_id = in ? id : 0;
		g.loaded[CARD] = g.unsaved[CARD] = false;
		set_part(CARD, NULL);
	}
	jars_unlock(&g.lock);
	if (in)
		jars_check();
}

bool jars_wait(unsigned ms) {
	for (unsigned t = 0;; t += 10) {
		jars_lock(&g.lock);
		bool busy = g.busy;
		jars_unlock(&g.lock);
		if (!busy || t >= ms)
			return !busy;
		usleep(10 * 1000);
	}
}

/* With g.lock held: everything is read again. */
static void forget(void) {
	for (unsigned which = 0; which < PARTS; which++) {
		atomic_fetch_add(&g.turn[which], 1);
		g.loaded[which] = g.unsaved[which] = false;
		set_part(which, NULL);
	}
}

void jars_roots(const char *phone, const char *card, const char *cache) {
	jars_lock(&g.lock);
	snprintf(g.root[PHONE], sizeof(g.root[PHONE]), "%s", phone);
	snprintf(g.root[CARD], sizeof(g.root[CARD]), "%s", card);
	snprintf(g.cache, sizeof(g.cache), "%s", cache);
	forget();
	jars_unlock(&g.lock);
	jar_icons_dir(cache);
}

void jars_dir(const char *dir) {
	jars_lock(&g.lock);
	snprintf(g.dir, sizeof(g.dir), "%s", dir);
	forget();
	jars_unlock(&g.lock);
	jars_check();
}
