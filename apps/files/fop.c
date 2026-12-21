/* SPDX-License-Identifier: MIT */
/* File operations off the UI thread (fop.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fs.h>

#include "fop.h"

#define CHUNK (16 * 1024)
#ifndef FOP_STACK_SIZE
#define FOP_STACK_SIZE (16 * 1024)
#endif
#define UNIQUE_MAX 999

struct fop {
	pthread_t thread;
	pthread_mutex_t lock;
	struct fop_progress p; /* under lock */
	atomic_bool cancel;
	bool created; /* worker owns the copy destination */
	int kind;
	struct fop_scan scan;
	char src[FOP_PATH_MAX], dst[FOP_PATH_MAX];
	uint8_t *buf;
};

/* --- Paths ---------------------------------------------------------------------------------- */

static bool skip(const char *name) {
	return !strcmp(name, ".") || !strcmp(name, "..");
}

/* Appends "/name" to path (of length *n); false if it doesn't fit. */
static bool push(char *path, size_t *n, const char *name) {
	size_t l = strlen(name);
	if (*n + 1 + l + 1 > FOP_PATH_MAX)
		return false;
	path[(*n)++] = '/';
	memcpy(path + *n, name, l + 1);
	*n += l;
	return true;
}

static const char *base_name(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

/* The names in a folder (no "." and ".."), malloc'd; *count of them. NULL with *err on failure,
   or for an empty folder (then *err is 0). */
static char **names_of(const char *dir, unsigned *count, int *err) {
	DIR *d = opendir(dir);
	char **v = NULL;
	unsigned n = 0, cap = 0;
	*count = 0;
	*err = 0;
	if (!d) {
		*err = -errno;
		return NULL;
	}
	struct dirent *e;
	errno = 0;
	while ((e = readdir(d))) {
		if (skip(e->d_name))
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			char **nv = realloc(v, cap * sizeof(*v));
			if (!nv)
				goto nomem;
			v = nv;
		}
		if (!(v[n] = strdup(e->d_name)))
			goto nomem;
		n++;
	}
	if (errno)
		*err = -errno;
	closedir(d);
	*count = n;
	return v;
nomem:
	closedir(d);
	for (unsigned i = 0; i < n; i++)
		free(v[i]);
	free(v);
	*err = -ENOMEM;
	return NULL;
}

static void free_names(char **v, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

/* --- Scan, space, names --------------------------------------------------------------------- */

static void note_name(struct fop_scan *out, const char *name) {
	size_t l = strlen(name);
	if (l > out->name_max) {
		out->name_max = l;
		snprintf(out->long_name, sizeof(out->long_name), "%s", name);
	}
}

static int scan_at(char *path, size_t n, unsigned depth, struct fop_scan *out, fop *op) {
	if (op && atomic_load(&op->cancel))
		return -ECANCELED;
	struct stat st;
	if (stat(path, &st) != 0)
		return -errno;
	note_name(out, base_name(path));
	if (!S_ISDIR(st.st_mode)) {
		out->files++;
		out->bytes += (uint64_t)st.st_size;
		return 0;
	}
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	out->dirs++;
	unsigned count;
	int err;
	char **v = names_of(path, &count, &err);
	for (unsigned i = 0; i < count && !err; i++) {
		size_t m = n;
		if (!push(path, &m, v[i]))
			err = -ENAMETOOLONG;
		else
			err = scan_at(path, m, depth + 1, out, op);
		path[n] = '\0';
	}
	free_names(v, count);
	return err;
}

int fop_scan(const char *path, struct fop_scan *out) {
	char p[FOP_PATH_MAX];
	memset(out, 0, sizeof(*out));
	if (snprintf(p, sizeof(p), "%s", path) >= (int)sizeof(p))
		return -ENAMETOOLONG;
	return scan_at(p, strlen(p), 0, out, NULL);
}

uint64_t fop_need(const struct fop_scan *scan, uint64_t bsize, unsigned dir_blocks) {
	if (!bsize)
		return scan->bytes;
	/* Each file's last block is partly used: at most one more block per file. */
	uint64_t blocks = (scan->bytes + bsize - 1) / bsize + scan->files;
	return (blocks + (uint64_t)scan->dirs * dir_blocks) * bsize;
}

int fop_unique(const char *dir, const char *name, bool is_dir, char *out, size_t len) {
	const char *dot = is_dir ? NULL : strrchr(name, '.');
	if (dot == name)
		dot = NULL;
	size_t base = dot ? (size_t)(dot - name) : strlen(name);
	struct stat st;
	for (unsigned i = 1; i <= UNIQUE_MAX; i++) {
		int r = i == 1 ? snprintf(out, len, "%s/%s", dir, name)
		               : snprintf(out, len, "%s/%.*s (%u)%s", dir, (int)base, name, i,
		                         dot ? dot : "");
		if (r < 0 || (size_t)r >= len)
			return -ENAMETOOLONG;
		if (lstat(out, &st) != 0)
			return errno == ENOENT ? 0 : -errno;
	}
	return -EEXIST;
}

static int remove_at(char *path, size_t n, unsigned depth, fop *op) {
	struct stat st;
	if (op && atomic_load(&op->cancel))
		return -ECANCELED;
	if (lstat(path, &st) != 0)
		return -errno;
	if (!S_ISDIR(st.st_mode)) {
		if (op && op->kind == FOP_DELETE) {
			pthread_mutex_lock(&op->lock);
			op->p.index++;
			snprintf(op->p.item, sizeof(op->p.item), "%s", base_name(path));
			pthread_mutex_unlock(&op->lock);
		}
		int err = unlink(path) == 0 ? 0 : -errno;
		if (op && op->kind == FOP_DELETE && !err) {
			pthread_mutex_lock(&op->lock);
			op->p.done += (uint64_t)st.st_size;
			pthread_mutex_unlock(&op->lock);
		}
		return err;
	}
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	unsigned count;
	int err;
	char **v = names_of(path, &count, &err);
	for (unsigned i = 0; i < count && !err; i++) {
		size_t m = n;
		if (!push(path, &m, v[i]))
			err = -ENAMETOOLONG;
		else
			err = remove_at(path, m, depth + 1, op);
		path[n] = '\0';
	}
	free_names(v, count);
	if (!err && op && atomic_load(&op->cancel))
		return -ECANCELED;
	if (!err && rmdir(path) != 0)
		err = -errno;
	return err;
}

int fop_remove_tree(const char *path) {
	char p[FOP_PATH_MAX];
	if (snprintf(p, sizeof(p), "%s", path) >= (int)sizeof(p))
		return -ENAMETOOLONG;
	return remove_at(p, strlen(p), 0, NULL);
}

/* --- The thread ----------------------------------------------------------------------------- */

#ifdef FW89_DEBUG
/*
 * Test hook of debug builds (test/emu/files_test.py): while the file below exists, a copy stops
 * once it has copied at least as many bytes as the file is long, so a screenshot of the progress
 * dialog is always the same and the card can be pulled in the middle of a file.
 */
#define PAUSE_FILE FW89_DIR_APPS "/files.pause"

static void test_pause(fop *op) {
	struct stat st;
	bool told = false;
	while (!atomic_load(&op->cancel) && stat(PAUSE_FILE, &st) == 0) {
		pthread_mutex_lock(&op->lock);
		uint64_t done = op->p.done;
		pthread_mutex_unlock(&op->lock);
		if (done < (uint64_t)st.st_size)
			return;
		/* The test shoots the dialog only once the copy stands still. */
		if (!told) {
			printf("files: paused at %llu\n", (unsigned long long)done);
			told = true;
		}
		usleep(50 * 1000);
	}
}
#else
static void test_pause(fop *op) {
	(void)op;
}
#endif

static int copy_file(fop *op, const char *from, const char *to, const struct stat *st) {
	pthread_mutex_lock(&op->lock);
	op->p.index++;
	snprintf(op->p.item, sizeof(op->p.item), "%s", base_name(from));
	pthread_mutex_unlock(&op->lock);
	test_pause(op);
	int in = open(from, O_RDONLY);
	if (in < 0) {
		int err = -errno;
		printf("files: open %s failed %d\n", from, err);
		return err;
	}
	int out = open(to, O_WRONLY | O_CREAT | O_EXCL, st->st_mode & 0777 ? st->st_mode & 0777 : 0644);
	if (out < 0) {
		int err = -errno;
		close(in);
		return err;
	}
	op->created = true;
	uint64_t copied = 0;
	int err = 0;
	for (;;) {
		if (atomic_load(&op->cancel)) {
			err = -ECANCELED;
			break;
		}
		ssize_t r = read(in, op->buf, CHUNK);
		if (r < 0) {
			err = -errno;
			printf("files: read %s failed %d at %llu\n", from, err, (unsigned long long)copied);
			break;
		}
		if (r == 0) {
			/* A cross-volume move removes the source after a successful copy.
			   Never treat an early EOF or a changed length as success. */
			if (S_ISREG(st->st_mode) && copied != (uint64_t)st->st_size)
				err = -EIO;
			break;
		}
		for (ssize_t o = 0; o < r;) {
			ssize_t w = write(out, op->buf + o, (size_t)(r - o));
			if (w < 0) {
				err = -errno;
				break;
			}
			if (w == 0) {
				err = -ENOSPC;
				break;
			}
			o += w;
		}
		if (err)
			break;
		copied += (uint64_t)r;
		pthread_mutex_lock(&op->lock);
		op->p.done += (uint64_t)r;
		pthread_mutex_unlock(&op->lock);
		test_pause(op);
	}
	close(in);
	/* A cross-volume move will unlink the source after this copy. */
	if (!err && op->kind == FOP_MOVE && fsync(out) < 0)
		err = -errno;
	if (close(out) != 0 && !err)
		err = -errno;
	return err;
}

static int copy_at(fop *op, char *from, size_t nf, char *to, size_t nt, unsigned depth) {
	struct stat st;
	if (stat(from, &st) != 0)
		return -errno;
	if (!S_ISDIR(st.st_mode))
		return copy_file(op, from, to, &st);
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	if (mkdir(to, 0755) != 0)
		return -errno;
	op->created = true;
	unsigned count;
	int err;
	char **v = names_of(from, &count, &err);
	for (unsigned i = 0; i < count && !err; i++) {
		size_t mf = nf, mt = nt;
		if (atomic_load(&op->cancel))
			err = -ECANCELED;
		else if (!push(from, &mf, v[i]) || !push(to, &mt, v[i]))
			err = -ENAMETOOLONG;
		else
			err = copy_at(op, from, mf, to, mt, depth + 1);
		from[nf] = '\0';
		to[nt] = '\0';
	}
	free_names(v, count);
	return err;
}

static int copy_or_move(fop *op) {
	char from[FOP_PATH_MAX], to[FOP_PATH_MAX];
	struct stat st;
	if (lstat(op->dst, &st) == 0)
		return -EEXIST;
	if (errno != ENOENT)
		return -errno;
	if (atomic_load(&op->cancel))
		return -ECANCELED;
	if (op->kind == FOP_MOVE) {
		if (rename(op->src, op->dst) == 0)
			return 0;
		if (errno != EXDEV)
			return -errno;
	}
	strcpy(from, op->src);
	strcpy(to, op->dst);
	int err = copy_at(op, from, strlen(from), to, strlen(to), 0);
	if (!err && atomic_load(&op->cancel))
		err = -ECANCELED;
	if (err && op->created)
		fop_remove_tree(op->dst);
	if (!err && op->kind == FOP_MOVE)
		return remove_at(from, strlen(from), 0, op);
	return err;
}

static void *run(void *arg) {
	fop *op = arg;
	int err;
	if (op->kind == FOP_SCAN) {
		err = scan_at(op->src, strlen(op->src), 0, &op->scan, op);
	} else if (op->kind == FOP_DELETE) {
		char p[FOP_PATH_MAX];
		strcpy(p, op->src);
		err = remove_at(p, strlen(p), 0, op);
	} else {
		err = copy_or_move(op);
	}
	pthread_mutex_lock(&op->lock);
	op->p.finished = true;
	op->p.err = err;
	pthread_mutex_unlock(&op->lock);
	return NULL;
}

fop *fop_start(int kind, const char *src, const char *dst, const struct fop_scan *scan, int prio,
        int *err) {
	fop *op = calloc(1, sizeof(*op));
	*err = -ENOMEM;
	if (!op)
		return NULL;
	op->kind = kind;
	if (kind != FOP_SCAN) {
		op->p.files = scan->files;
		op->p.total = scan->bytes;
	}
	atomic_init(&op->cancel, false);
	if (snprintf(op->src, sizeof(op->src), "%s", src) >= (int)sizeof(op->src) ||
	        snprintf(op->dst, sizeof(op->dst), "%s", dst ? dst : "") >= (int)sizeof(op->dst)) {
		free(op);
		*err = -ENAMETOOLONG;
		return NULL;
	}
	if (kind != FOP_DELETE && kind != FOP_SCAN && !(op->buf = malloc(CHUNK))) {
		free(op);
		return NULL;
	}
	pthread_mutex_init(&op->lock, NULL);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, FOP_STACK_SIZE);
	if (prio > 0) {
		struct sched_param sp = {.sched_priority = prio};
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
		pthread_attr_setschedparam(&attr, &sp);
	}
	int r = pthread_create(&op->thread, &attr, run, op);
	if (r != 0 && prio > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		r = pthread_create(&op->thread, &attr, run, op);
	}
	pthread_attr_destroy(&attr);
	if (r != 0) {
		pthread_mutex_destroy(&op->lock);
		free(op->buf);
		free(op);
		*err = -r;
		return NULL;
	}
	*err = 0;
	return op;
}

void fop_get(fop *op, struct fop_progress *out) {
	pthread_mutex_lock(&op->lock);
	*out = op->p;
	pthread_mutex_unlock(&op->lock);
}

void fop_cancel(fop *op) {
	atomic_store(&op->cancel, true);
}

int fop_finish_scan(fop *op, struct fop_scan *out) {
	pthread_join(op->thread, NULL);
	if (out)
		*out = op->scan;
	int err = op->p.err;
	pthread_mutex_destroy(&op->lock);
	free(op->buf);
	free(op);
	return err;
}

int fop_finish(fop *op) {
	return fop_finish_scan(op, NULL);
}
