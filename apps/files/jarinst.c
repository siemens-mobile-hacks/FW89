/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/fs.h>

#include "jarinst.h"

#define NUMBER_LEN 6 /* " (999)" */
#define NEW ".new"

static const char *base_of(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

struct jarinst *jarinst_new(struct fop_list *list) {
	struct jarinst *j = calloc(1, sizeof(*j));
	if (j)
		j->items = calloc(list->n, sizeof(*j->items));
	if (!j || !j->items) {
		free(j);
		return NULL;
	}
	j->list = fop_list_hold(list);
	atomic_init(&j->refs, 1);
	return j;
}

struct jarinst *jarinst_hold(struct jarinst *j) {
	atomic_fetch_add(&j->refs, 1);
	return j;
}

void jarinst_put(void *p) {
	struct jarinst *j = p;
	if (!j || atomic_fetch_sub(&j->refs, 1) != 1)
		return;
	for (unsigned i = 0; i < j->list->n; i++) {
		struct jarinst_item *it = &j->items[i];
		free(it->jar);
		free(it->jad);
		free(it->name);
		free(it->vendor);
		free(it->version);
		free(it->old);
		free(it->old_version);
		free(it->at);
	}
	free(j->items);
	fop_list_put(j->list);
	free(j);
}

/* --- What there is to install ---------------------------------------------------------------- */

/* -ENOMEM, or the entry's own fault in it->err. */
static int read_item(struct jarinst *j, unsigned i) {
	struct jarinst_item *it = &j->items[i];
	char path[FOP_PATH_MAX], other[FOP_PATH_MAX];
	struct jar_info info;
	struct stat st;
	fop_list_path(j->list, i, path);
	size_t n = strlen(path);
	const char *jar = path, *jad = other;
	if (n > 4 && !strcasecmp(path + n - 4, ".jad")) {
		if (!jar_of_jad(path, other, sizeof(other))) {
			it->err = -ENOENT;
			return 0;
		}
		jar = other;
		jad = path;
	} else {
		jar_jad(path, other, sizeof(other));
	}
	if (stat(jar, &st) != 0) {
		it->err = -errno;
		return 0;
	}
	it->jar_bytes = (uint64_t)st.st_size;
	if (stat(jad, &st) == 0 && S_ISREG(st.st_mode))
		it->jad_bytes = (uint64_t)st.st_size;
	else
		jad = NULL;
	it->err = jar_suite(jar, jad, &info);
	if (!info.name[0])
		snprintf(info.name, sizeof(info.name), "%.*s", (int)(strlen(base_of(jar)) - 4), base_of(jar));
	it->jar = strdup(jar);
	it->jad = jad ? strdup(jad) : NULL;
	it->name = strdup(info.name);
	it->vendor = strdup(info.vendor);
	it->version = strdup(info.version);
	return it->jar && (it->jad || !jad) && it->name && it->vendor && it->version ? 0 : -ENOMEM;
}

/* A .jad beside its .jar, both marked, is one program. Of two .jar files with the same program the
   first counts. */
static void sort_out(struct jarinst *j) {
	unsigned n = j->list->n;
	for (unsigned i = 0; i < n; i++) {
		struct jarinst_item *it = &j->items[i];
		const char *name = fop_list_name(j->list, i);
		bool jad = !strcasecmp(name + strlen(name) - 4, ".jad");
		for (unsigned k = 0; k < n && it->jar && !it->same; k++) {
			const struct jarinst_item *other = &j->items[k];
			if (k == i || !other->jar || other->same)
				continue;
			if (!strcmp(it->jar, other->jar))
				it->same = jad;
			else if (k < i && !it->err && !other->err && !strcmp(it->name, other->name) &&
			         !strcmp(it->vendor, other->vendor))
				it->err = JARINST_TWICE;
		}
	}
}

struct looking {
	fop *op;
	struct jarinst *j;
};

static int found(void *ctx, const char *path, bool folder) {
	struct looking *l = ctx;
	struct java_jar jar;
	struct jar_info info;
	char jad[FW89_JAVA_PATH_MAX + 1];
	bool wanted = false;
	(void)folder;
	if (fop_stopped(l->op))
		return -ECANCELED;
	if (!jar_describe(&jar, path, NULL))
		return 0;
	/* The name in the .jad spares reading the jar, unless the title may be cut. */
	bool named = strcmp(jar.title, jar.name) && strlen(jar.title) < JAR_TITLE_MAX - 8;
	for (unsigned i = 0; i < l->j->list->n && !wanted; i++)
		wanted = !l->j->items[i].err && (!named || !strcmp(l->j->items[i].name, jar.title));
	if (!wanted)
		return 0;
	jar_jad(path, jad, sizeof(jad));
	jar_info(path, jad, &info);
	const char *name = info.name[0] ? info.name : jar.name;
	for (unsigned i = 0; i < l->j->list->n; i++) {
		struct jarinst_item *it = &l->j->items[i];
		if (it->err || it->same || strcmp(it->name, name) || strcmp(it->vendor, info.vendor))
			continue;
		/* Of several the one with the same file name. */
		if (it->old && strcasecmp(base_of(path), base_of(it->jar)))
			continue;
		free(it->old);
		free(it->old_version);
		it->old = strdup(path);
		it->old_version = strdup(info.version);
		if (!it->old || !it->old_version)
			return -ENOMEM;
	}
	return 0;
}

int jarinst_look(fop *op, void *ctx) {
	struct jarinst *j = ctx;
	struct looking l = {op, j};
	int err = 0;
	for (unsigned i = 0; i < j->list->n && !err; i++) {
		fop_at(op, fop_list_name(j->list, i), i + 1, j->list->n);
		err = fop_stopped(op) ? -ECANCELED : read_item(j, i);
	}
	if (err)
		return err;
	sort_out(j);
	for (unsigned k = 0; k < 2; k++) {
		err = j->roots[k] ? jars_walk(j->roots[k], false, found, &l) : 0;
		if (err == -ECANCELED || err == -ENOMEM)
			return err;
	}
	for (unsigned i = 0; i < j->list->n; i++) {
		const struct jarinst_item *it = &j->items[i];
		j->programs += !it->same;
		j->good += !it->same && !it->err;
		j->replaces += !it->same && !it->err && it->old;
	}
	return 0;
}

uint64_t jarinst_need(const struct jarinst *j, const char *root, uint64_t bsize) {
	uint64_t need = 0;
	for (unsigned i = 0; i < j->list->n; i++) {
		const struct jarinst_item *it = &j->items[i];
		if (it->same || it->err ||
		        (it->old ? !fop_within(it->old, root) : strcmp(j->root, root) != 0))
			continue;
		struct fop_scan jar = {.files = 1, .bytes = it->jar_bytes, .dirs = 1};
		struct fop_scan jad = {.files = 1, .bytes = it->jad_bytes};
		need += fop_need(&jar, bsize, 1) + (it->jad ? fop_need(&jad, bsize, 1) : 0);
	}
	return need;
}

/* --- Where it goes --------------------------------------------------------------------------- */

/* s cut to max bytes at a character. */
static void cut(char *s, size_t max) {
	if (strlen(s) <= max)
		return;
	while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80)
		max--;
	s[max] = 0;
}

/* What a folder or a file for Java may be called, from what a program is called: without what a
   FAT card or the VM's class path (";") doesn't take, and with room for a number. */
static void clean(char *s, size_t max) {
	cut(s, max);
	for (char *c = s; *c; c++)
		if (strchr("/\\:*?\"<>|;", *c) || (unsigned char)*c < ' ' || *c == 0x7f)
			*c = '_';
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '.'))
		s[--n] = 0;
}

/* The folder of that name in dir, as it is written there; false when there is none. */
static bool folder_in(const char *dir, const char *name, char *out, size_t len) {
	DIR *d = opendir(dir);
	struct dirent *e;
	bool there = false;
	while (d && !there && (e = readdir(d)) != NULL)
		if (fw89_name_equals(e->d_name, name))
			there = (size_t)snprintf(out, len, "%s/%s", dir, e->d_name) < len;
	if (d)
		closedir(d);
	return there;
}

static bool has_jar(const char *dir) {
	DIR *d = opendir(dir);
	struct dirent *e;
	bool jar = d == NULL; /* a file, or one that can't be read: not for us */
	while (d && !jar && (e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		jar = n >= 4 && !strcasecmp(e->d_name + n - 4, ".jar");
	}
	if (d)
		closedir(d);
	return jar;
}

static int is_named(void *ctx, const char *path, bool folder) {
	(void)folder;
	return !strcasecmp(base_of(path), ctx);
}

/* Whether a program has that file name: they would share their saved data. */
static bool name_taken(const struct jarinst *j, char *name) {
	for (unsigned k = 0; k < 2; k++)
		if (j->roots[k] && jars_walk(j->roots[k], false, is_named, name) == 1)
			return true;
	return false;
}

/* The place of a new program: j->dir and j->jar. made: the folders that were not there. */
static int find_place(struct jarinst *j, const struct jarinst_item *it, bool made[2]) {
	char base[FW89_JAVA_NAME_MAX + 1], name[FW89_JAVA_NAME_MAX + 1], folder[FW89_JAVA_NAME_MAX + 1];
	char java[FW89_JAVA_PATH_MAX + 1];
	const char *file = base_of(it->jar);
	size_t max = FW89_JAVA_NAME_MAX - 4 - NUMBER_LEN;
	snprintf(base, sizeof(base), "%.*s", (int)(strlen(file) - 4), file);
	/* A name that fits is kept whole: it is that of the data saved when it ran where it lies. */
	clean(base, FW89_JAVA_NAME_MAX - 4);
	snprintf(folder, sizeof(folder), "%s", it->name);
	clean(folder, max);
	if (!base[0] || base[0] == '.')
		snprintf(base, sizeof(base), "%s", folder[0] && folder[0] != '.' ? folder : "Program");
	if (!folder[0] || folder[0] == '.') {
		snprintf(folder, sizeof(folder), "%s", base);
		clean(folder, max);
	}
	snprintf(name, sizeof(name), "%.*s.jar", FW89_JAVA_NAME_MAX - 4, base);
	for (unsigned i = 2; name_taken(j, name); i++) {
		if (i > 999)
			return -EEXIST;
		cut(base, max);
		snprintf(name, sizeof(name), "%.*s (%u).jar", (int)max, base, i);
	}
	if (!folder_in(j->root, FW89_JAVA_FOLDER, java, sizeof(java))) {
		snprintf(java, sizeof(java), "%s/%s", j->root, FW89_JAVA_FOLDER);
		if (mkdir(java, 0777) != 0)
			return -errno;
		made[0] = true;
	}
	if (!folder_in(java, folder, j->dir, sizeof(j->dir)) || has_jar(j->dir)) {
		int err = fop_unique(java, folder, true, j->dir, sizeof(j->dir));
		if (!err && mkdir(j->dir, 0777) != 0)
			err = -errno;
		if (err)
			return err;
		made[1] = true;
	}
	if ((size_t)snprintf(j->jar, sizeof(j->jar), "%s/%s", j->dir, name) > FW89_JAVA_PATH_MAX)
		return -ENAMETOOLONG;
	return 0;
}

/* --- Installing ------------------------------------------------------------------------------ */

static int gone(const char *path) {
	return unlink(path) == 0 || errno == ENOENT ? 0 : -errno;
}

static bool there(const char *path) {
	struct stat st;
	return lstat(path, &st) == 0;
}

/* Names beside j->jar for the old files to step aside to. */
static int find_aside(struct jarinst *j) {
	char base[FW89_JAVA_NAME_MAX + 1];
	const char *file = base_of(j->jar);
	snprintf(base, sizeof(base), "%.*s", (int)(strlen(file) - 4), file);
	cut(base, FW89_JAVA_NAME_MAX - 4 - NUMBER_LEN);
	for (unsigned i = 2; i <= 999; i++) {
		if ((size_t)snprintf(j->old_jar, sizeof(j->old_jar), "%s/%s (%u).jar", j->dir, base, i) >=
		        sizeof(j->old_jar))
			return -ENAMETOOLONG;
		jar_jad(j->old_jar, j->old_jad, sizeof(j->old_jad));
		if (!there(j->old_jar) && !there(j->old_jad))
			return 0;
	}
	return -EEXIST;
}

/* The new files get their names, the old ones step aside before; undone when one of it fails. The
   .jar comes last: until then no list has the new program. */
static int change_places(struct jarinst *j, bool jad) {
	const char *const step[4][2] = {{j->jar, j->old_jar}, {j->jad, j->old_jad},
	        {j->new_jad, j->jad}, {j->new_jar, j->jar}};
	const bool wanted[4] = {there(j->jar), there(j->jad), jad, true};
	int err = wanted[0] || wanted[1] ? find_aside(j) : 0;
	unsigned n = 0;
	while (!err && n < 4) {
		if (wanted[n] && rename(step[n][0], step[n][1]) != 0)
			err = -errno;
		else
			n++;
	}
	while (err && n-- > 0)
		if (wanted[n] && rename(step[n][1], step[n][0]) != 0 && n == 0)
			snprintf(j->old_left, sizeof(j->old_left), "%s", base_of(j->old_jar));
	if (err)
		return err;
	if ((wanted[0] && gone(j->old_jar)) || (wanted[1] && gone(j->old_jad)))
		snprintf(j->old_left, sizeof(j->old_left), "%s", base_of(j->old_jar));
	return 0;
}

/* The power went while files changed places: the old program is "<name> (2)" and "<name>.jar.new" is
   beside it. It gets its name back, which its saved data has. j->jar is where it is then. */
static void put_back(struct jarinst *j) {
	const char *file = base_of(j->jar), *number = strrchr(file, '(');
	char *end;
	if (!number || number - file < 2 || number[-1] != ' ' || !strtoul(number + 1, &end, 10) ||
	        strcasecmp(end, ").jar"))
		return;
	snprintf(j->old_jar, sizeof(j->old_jar), "%s", j->jar);
	jar_jad(j->old_jar, j->old_jad, sizeof(j->old_jad));
	size_t n = (size_t)(number - 1 - j->jar); /* without " (2)" */
	memcpy(j->new_jar, j->jar, n);
	snprintf(j->new_jar + n, sizeof(j->new_jar) - n, "%.4s" NEW, end + 1);
	if (!there(j->new_jar))
		return;
	*strrchr(j->new_jar, '.') = 0;
	if (there(j->new_jar) || rename(j->old_jar, j->new_jar) != 0)
		return;
	snprintf(j->jar, sizeof(j->jar), "%s", j->new_jar);
	jar_jad(j->jar, j->jad, sizeof(j->jad));
	if (there(j->old_jad) && !there(j->jad))
		rename(j->old_jad, j->jad);
}

static int install(fop *op, struct jarinst *j, struct jarinst_item *it) {
	bool made[2] = {false, false};
	int err = 0;
	if (it->old) {
		snprintf(j->jar, sizeof(j->jar), "%s", it->old);
		snprintf(j->dir, sizeof(j->dir), "%.*s", (int)(base_of(it->old) - it->old - 1), it->old);
		/* The question was about this one. */
		if (!there(it->old))
			err = there(j->dir) ? 0 : -ENODEV;
		else
			put_back(j);
	} else {
		err = find_place(j, it, made);
	}
	if (!err) {
		jar_jad(j->jar, j->jad, sizeof(j->jad));
		snprintf(j->new_jar, sizeof(j->new_jar), "%.*s" NEW, FW89_JAVA_PATH_MAX, j->jar);
		snprintf(j->new_jad, sizeof(j->new_jad), "%.*s" NEW, FW89_JAVA_PATH_MAX, j->jad);
		/* Of an install that the power cut off. */
		err = gone(j->new_jar);
		if (!err)
			err = gone(j->new_jad);
		if (!err)
			err = fop_bring(op, it->jar, j->new_jar);
		if (!err && it->jad)
			err = fop_bring(op, it->jad, j->new_jad);
		if (!err && it->old)
			err = java_end(it->old);
		if (!err && fop_stopped(op))
			err = -ECANCELED;
		if (!err)
			err = change_places(j, it->jad != NULL);
		if (err) {
			unlink(j->new_jar);
			unlink(j->new_jad);
		}
	}
	if (err) {
		if (made[1])
			rmdir(j->dir);
		if (made[0]) {
			snprintf(j->dir, sizeof(j->dir), "%s/%s", j->root, FW89_JAVA_FOLDER);
			rmdir(j->dir);
		}
		return err;
	}
	free(it->at);
	it->at = strdup(j->jar);
	return 0;
}

static bool hopeless(int err) {
	return err == -ECANCELED || err == -ENOSPC || err == -ENODEV || err == -EROFS || err == -ENOMEM;
}

int jarinst_run(fop *op, void *ctx) {
	struct jarinst *j = ctx;
	unsigned done = 0;
	uint64_t total = 0;
	int first = 0;
	bool stop = false;
	for (unsigned i = 0; i < j->list->n; i++)
		if (!j->items[i].same && !j->items[i].err)
			total += j->items[i].jar_bytes + j->items[i].jad_bytes;
	fop_total(op, total);
	for (unsigned i = 0; i < j->list->n && !stop; i++) {
		struct jarinst_item *it = &j->items[i];
		if (it->same)
			continue;
		int err = it->err;
		if (!err) {
			fop_at(op, it->name, ++done, j->good);
			err = fop_stopped(op) ? -ECANCELED : install(op, j, it);
			stop = hopeless(err);
			it->err = err;
			j->installed += !err;
		}
		if (err != -ECANCELED)
			fop_item_done(op, i, err, stop);
		if (err && (!first || stop))
			first = err;
	}
	for (unsigned i = 0; i < j->list->n; i++)
		for (unsigned k = 0; j->items[i].same && k < j->list->n; k++)
			if (!j->items[k].same && j->items[k].jar && !strcmp(j->items[k].jar, j->items[i].jar) &&
			        j->list->items[k].err != FOP_WAITING)
				j->list->items[i].err = j->list->items[k].err;
	return first;
}
