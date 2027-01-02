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
#include <time.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/fs.h>
#include <fw89/system/fop.h>

#define CHUNK (16 * 1024)
#ifndef FOP_STACK_SIZE
#define FOP_STACK_SIZE (16 * 1024)
#endif
#define UNIQUE_MAX 999

#define REPORT_MS 200 /* between a copy's reports to the dialog */

struct fop {
	void (*post)(int);
	int signal;
	uint64_t reported; /* ms, when the dialog was last told */
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t answered;
	struct fop_progress p; /* under lock, as answer and answer_all */
	int answer;            /* enum fop_both */
	bool answer_all;
	atomic_bool cancel;
	bool created; /* worker owns the copy destination */
	bool made;    /* copy_file has made its file */
	bool across;  /* src and dst are on two drives (a rename said so) */
	bool renamed; /* the last file or tree came by a rename */
	int kind;
	enum fop_onto onto; /* of the entry at hand; each: as asked for */
	enum fop_onto each;
	enum fop_both both, both_folders; /* the answers for all */
	struct fop_list *list;
	struct fop_item *item;  /* the entry at hand */
	uint32_t copied_before; /* p.copied when it began */
	struct fop_scan scan;
	struct fop_there there;
	/* Free names beside what is replaced. Here, not on the stack below copy_at's recursion. */
	char beside[FOP_PATH_MAX], aside[FOP_PATH_MAX];
	char src[FOP_PATH_MAX], dst[FOP_PATH_MAX]; /* the entry's */
	char to[FOP_PATH_MAX];                     /* fop_start_list's dst */
	uint8_t *buf;
	char *log; /* what a move copied, in order (log_add) */
	size_t log_len, log_cap;
	fop_work work; /* FOP_WORK */
	void (*release)(void *ctx);
	void *ctx;
	atomic_int refs; /* the thread and the app; the last to let go frees */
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
	while ((errno = 0, e = readdir(d))) {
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

bool fop_within(const char *path, const char *dir) {
	char a[256], b[256];
	for (;;) {
		path += strspn(path, "/");
		dir += strspn(dir, "/");
		size_t n = strcspn(path, "/"), m = strcspn(dir, "/");
		if (!m)
			return true;
		if (!n || n >= sizeof(a) || m >= sizeof(b))
			return false;
		snprintf(a, sizeof(a), "%.*s", (int)n, path);
		snprintf(b, sizeof(b), "%.*s", (int)m, dir);
		if (!fw89_name_equals(a, b))
			return false;
		path += n;
		dir += m;
	}
}

static bool same_path(const char *a, const char *b) {
	return fop_within(a, b) && fop_within(b, a);
}

static bool on_card(const char *path) {
	size_t n = strlen(FW89_FOLDER_CARD);
	return !strncmp(path, FW89_FOLDER_CARD, n) && (path[n] == '/' || !path[n]);
}

/* --- Lists of entries ----------------------------------------------------------------------- */

static struct fop_list *list_at(const char *dir, size_t n, bool slash) {
	struct fop_list *l = calloc(1, sizeof(*l));
	if (!l || n + 2 > sizeof(l->dir)) {
		free(l);
		return NULL;
	}
	snprintf(l->dir, sizeof(l->dir), "%.*s%s", (int)n, dir, slash ? "/" : "");
	atomic_init(&l->refs, 1);
	return l;
}

struct fop_list *fop_list_new(const char *dir) {
	size_t n = strlen(dir);
	return list_at(dir, n, n && dir[n - 1] != '/');
}

int fop_list_add(struct fop_list *l, const char *name, bool dir) {
	size_t len = strlen(name) + 1;
	if (strlen(l->dir) + len > FOP_PATH_MAX)
		return -ENAMETOOLONG;
	if (l->n == l->cap) {
		unsigned cap = l->cap ? l->cap * 2 : 1;
		struct fop_item *items = realloc(l->items, cap * sizeof(*items));
		if (!items)
			return -ENOMEM;
		l->items = items;
		l->cap = cap;
	}
	if (l->names_len + len > l->names_cap) {
		size_t cap = l->names_cap * 2 > l->names_len + len ? l->names_cap * 2 : l->names_len + len;
		char *names = realloc(l->names, cap);
		if (!names)
			return -ENOMEM;
		l->names = names;
		l->names_cap = cap;
	}
	l->items[l->n++] = (struct fop_item){
	        .name = (uint32_t)l->names_len, .files = dir ? 0 : 1, .err = FOP_WAITING, .dir = dir};
	memcpy(l->names + l->names_len, name, len);
	l->names_len += len;
	return 0;
}

struct fop_list *fop_list_of(const char *path, bool dir) {
	const char *name = base_name(path);
	struct fop_list *l = list_at(path, (size_t)(name - path), false);
	if (l && fop_list_add(l, name, dir)) {
		fop_list_put(l);
		return NULL;
	}
	return l;
}

struct fop_list *fop_list_hold(struct fop_list *l) {
	atomic_fetch_add(&l->refs, 1);
	return l;
}

void fop_list_put(struct fop_list *l) {
	if (!l || atomic_fetch_sub(&l->refs, 1) != 1)
		return;
	free(l->items);
	free(l->names);
	free(l);
}

const char *fop_list_name(const struct fop_list *l, unsigned i) {
	const char *path = l->names + l->items[i].name;
	return l->clipboard ? base_name(path) : path;
}

void fop_list_path(const struct fop_list *l, unsigned i, char out[FOP_PATH_MAX]) {
	snprintf(out, FOP_PATH_MAX, "%s%s", l->dir, l->names + l->items[i].name);
}

static const struct fop_list *sorting; /* under sort_lock */
static pthread_mutex_t sort_lock = PTHREAD_MUTEX_INITIALIZER;

static int by_name(const void *a, const void *b) {
	return fw89_name_compare(fop_list_name(sorting, *(const uint32_t *)a),
	        fop_list_name(sorting, *(const uint32_t *)b));
}

/* Notes two entries of one name. Such names sort together, apart from "01" beside "1". */
static int find_twice(struct fop_list *l) {
	l->twice = false;
	if (l->n < 2)
		return 0;
	uint32_t *order = malloc(l->n * sizeof(*order));
	if (!order)
		return -ENOMEM;
	for (uint32_t i = 0; i < l->n; i++)
		order[i] = i;
	pthread_mutex_lock(&sort_lock);
	sorting = l;
	qsort(order, l->n, sizeof(*order), by_name);
	pthread_mutex_unlock(&sort_lock);
	for (unsigned i = 0; i < l->n && !l->twice; i++)
		for (unsigned k = i + 1; k < l->n && k <= i + 4 && !l->twice; k++)
			if (fw89_name_equals(fop_list_name(l, order[i]), fop_list_name(l, order[k]))) {
				l->twice = true;
				l->twice_at = order[k];
			}
	free(order);
	return 0;
}

/* --- Scan, space, names --------------------------------------------------------------------- */

static bool fat_refuses(const char *name) {
	return strpbrk(name, "\\:*?\"<>|\x7f") || !name[strspn(name, " .")];
}

static void note_name(struct fop_scan *out, const char *name) {
	size_t l = fw89_file_name_utf16_units(name);
	if (l > out->name_max) {
		out->name_max = l;
		snprintf(out->long_name, sizeof(out->long_name), "%s", name);
	}
	if (!out->bad_name[0] && fat_refuses(name))
		snprintf(out->bad_name, sizeof(out->bad_name), "%s", name);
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
		out->protected += !(st.st_mode & S_IWUSR);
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

/* enum fop_there_kind of what path is, with a file's size, or a negative errno. Not inlined: its
   struct stat would be in every frame of look_at's recursion. */
static __attribute__((noinline)) int kind_at(const char *path, uint64_t *size) {
	struct stat st;
	if (lstat(path, &st) != 0)
		return -errno;
	*size = (uint64_t)st.st_size;
	return S_ISDIR(st.st_mode) ? FOP_FOLDER : FOP_FILE;
}

/* Counts the files of the folder from whose place in the folder to is taken. */
static int look_at(char *from, size_t nf, char *to, size_t nt, unsigned depth,
        struct fop_there *there, fop *op) {
	unsigned count;
	int err;
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	char **v = names_of(from, &count, &err);
	for (unsigned i = 0; i < count && !err; i++) {
		size_t mf = nf, mt = nt;
		uint64_t size;
		int old, new = 0;
		if (op && atomic_load(&op->cancel))
			err = -ECANCELED;
		else if (!push(from, &mf, v[i]) || !push(to, &mt, v[i]))
			err = -ENAMETOOLONG;
		else if ((old = kind_at(to, &size)) < 0)
			err = old == -ENOENT || old == -EINVAL ? 0 : old;
		else if ((new = kind_at(from, &size)) < 0)
			err = new;
		else if (new == FOP_FOLDER &&old == FOP_FOLDER)
			err = look_at(from, mf, to, mt, depth + 1, there, op);
		else if (new == FOP_FILE) {
			there->both++;
			there->both_bytes += size;
		}
		from[nf] = '\0';
		to[nt] = '\0';
	}
	free_names(v, count);
	return err;
}

/* Adds what the entry src holds to *out, and what has the name it is to get to *there. */
static int look(const char *src, const char *dst, bool one, struct fop_scan *out,
        struct fop_there *there, fop *op) {
	char from[FOP_PATH_MAX], to[FOP_PATH_MAX];
	struct stat was;
	uint32_t dirs = out->dirs;
	uint64_t bytes = out->bytes;
	if (snprintf(from, sizeof(from), "%s", src) >= (int)sizeof(from) ||
	        snprintf(to, sizeof(to), "%s", dst) >= (int)sizeof(to))
		return -ENAMETOOLONG;
	int err = scan_at(from, strlen(from), 0, out, op);
	if (err || !dst[0])
		return err;
	if (lstat(to, &was) != 0) /* EINVAL: a name FAT refuses (out->bad_name) */
		return errno == ENOENT || errno == EINVAL ? 0 : -errno;
	bool dir = out->dirs != dirs, old_dir = S_ISDIR(was.st_mode);
	if (!one) {
		if (same_path(src, dst))
			return 0;
		if (!dir) {
			there->both++;
			there->both_bytes += out->bytes - bytes;
		} else if (old_dir && !fop_within(src, dst)) {
			there->folders++;
			return look_at(from, strlen(from), to, strlen(to), 0, there, op);
		}
		return 0;
	}
	there->kind = old_dir ? FOP_FOLDER : FOP_FILE;
	if (!old_dir) {
		there->old_bytes = (uint64_t)was.st_size;
	} else if (dir) {
		struct fop_scan old = {0};
		/* What can't be counted frees no room for sure. */
		if (scan_at(to, strlen(to), 0, &old, op) == 0)
			there->old_bytes = old.bytes;
		return look_at(from, strlen(from), to, strlen(to), 0, there, op);
	}
	return 0;
}

int fop_look(const char *src, const char *dst, struct fop_scan *out, struct fop_there *there) {
	memset(out, 0, sizeof(*out));
	memset(there, 0, sizeof(*there));
	return look(src, dst, true, out, there, NULL);
}

uint64_t fop_need(const struct fop_scan *scan, uint64_t bsize, unsigned dir_blocks) {
	if (!bsize)
		return scan->bytes;
	/* Each file's last block is partly used: at most one more block per file. */
	uint64_t blocks = (scan->bytes + bsize - 1) / bsize + scan->files;
	return (blocks + (uint64_t)scan->dirs * dir_blocks) * bsize;
}

/* The bytes of name's first n that leave room for " (999)" and ext in a name on the drive. */
static size_t cut_base(const char *name, size_t n, const char *ext, bool card) {
	size_t max = card ? 255 : FW89_FILE_NAME_MAX_UTF16_UNITS, units = 6 + fw89_file_name_utf16_units(ext), i = 0;
	while (i < n) {
		size_t next = i + 1;
		while (next < n && ((unsigned char)name[next] & 0xC0) == 0x80)
			next++;
		units += next - i > 3 ? 2 : 1;
		if (units > max || next + 6 + strlen(ext) > 255)
			break;
		i = next;
	}
	return i;
}

static int unique(
        const char *dir, size_t ndir, const char *name, bool is_dir, char *out, size_t len) {
	const char *dot = is_dir ? NULL : strrchr(name, '.');
	if (dot == name || (dot && strlen(dot) > 32))
		dot = NULL;
	const char *ext = dot ? dot : "";
	size_t base = cut_base(name, strlen(name) - strlen(ext), ext, on_card(dir));
	struct stat st;
	for (unsigned i = 1; i <= UNIQUE_MAX; i++) {
		int r = i == 1 ? snprintf(out, len, "%.*s/%s", (int)ndir, dir, name)
		               : snprintf(out, len, "%.*s/%.*s (%u)%s", (int)ndir, dir, (int)base, name, i,
		                         ext);
		if (r < 0 || (size_t)r >= len)
			return -ENAMETOOLONG;
		if (lstat(out, &st) != 0)
			return errno == ENOENT ? 0 : -errno;
	}
	return -EEXIST;
}

int fop_unique(const char *dir, const char *name, bool is_dir, char *out, size_t len) {
	return unique(dir, strlen(dir), name, is_dir, out, len);
}

/* A free name beside path, which exists. */
static int beside(const char *path, bool is_dir, char out[FOP_PATH_MAX]) {
	const char *name = base_name(path);
	return unique(path, (size_t)(name - path) - 1, name, is_dir, out, FOP_PATH_MAX);
}

static int remove_at(char *path, size_t n, unsigned depth, fop *op) {
	struct stat st;
	if (op && atomic_load(&op->cancel))
		return -ECANCELED;
	/* What another program has deleted out of the folder meanwhile doesn't stop the rest. */
	if (lstat(path, &st) != 0)
		return depth && errno == ENOENT ? 0 : -errno;
	if (!S_ISDIR(st.st_mode)) {
		if (op && op->kind == FOP_DELETE) {
			pthread_mutex_lock(&op->lock);
			op->p.index++;
			if (op->post && !(op->p.index % 32))
				op->post(op->signal);
			snprintf(op->p.item, sizeof(op->p.item), "%s", base_name(path));
			pthread_mutex_unlock(&op->lock);
		}
		int err = unlink(path) == 0 || (depth && errno == ENOENT) ? 0 : -errno;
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

#ifdef FW89_DIAGNOSTICS
/*
 * Test hook of application builds (test/emu/files_test.py): while the file below exists, a copy
 * stops once it has copied at least as many bytes as the file is long, so a screenshot of the
 * progress dialog is always the same and the card can be pulled in the middle of a file.
 */
#define PAUSE_FILE FW89_FOLDER_APPS "/pause"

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
			if (op->post)
				op->post(op->signal);
		}
		usleep(50 * 1000);
	}
}
#else
static void test_pause(fop *op) {
	(void)op;
}
#endif

/* --- What a move to another drive may delete ------------------------------------------------ */

/*
 * Only what was copied, as it was when it was copied: a file that came or changed meanwhile (a
 * received file, a recording) has no copy. The log is the copy's walk: LOG_DIR name, LOG_FILE
 * struct copied name, and LOG_UP at a folder's end; names end in NUL, the top one's is empty.
 */
enum {
	LOG_DIR = 'D',
	LOG_FILE = 'F',
	LOG_UP = 'U'
};

struct copied {
	off_t size;
	struct timespec mtime;
};

static int log_add(fop *op, char kind, const struct stat *st, const char *name) {
	if (op->kind != FOP_MOVE)
		return 0;
	size_t n = 1 + (kind == LOG_FILE ? sizeof(struct copied) : 0) +
	           (kind == LOG_UP ? 0 : strlen(name) + 1);
	if (op->log_len + n > op->log_cap) {
		size_t cap = op->log_cap ? op->log_cap * 2 : 1024;
		char *log = realloc(op->log, cap); /* n is at most a name and 32 bytes */
		if (!log)
			return -ENOMEM;
		op->log = log;
		op->log_cap = cap;
	}
	char *p = op->log + op->log_len;
	*p++ = kind;
	if (kind == LOG_FILE) {
		struct copied c = {.size = st->st_size, .mtime = st->st_mtim};
		memcpy(p, &c, sizeof(c));
		p += sizeof(c);
	}
	if (kind != LOG_UP)
		strcpy(p, name);
	op->log_len += n;
	return 0;
}

/* Sets a flag of op->p. */
static void note(fop *op, bool *flag) {
	pthread_mutex_lock(&op->lock);
	*flag = true;
	pthread_mutex_unlock(&op->lock);
}

/* Deletes the logged source. 0, the first error, or -ENOTEMPTY when something was left. */
static int remove_copied(fop *op) {
	char path[FOP_PATH_MAX];
	size_t n = strlen(op->src);
	bool left = false;
	note(op, &op->p.removing);
	strcpy(path, op->src);
	for (const char *p = op->log, *end = p + op->log_len; p < end;) {
		if (atomic_load(&op->cancel))
			return -ECANCELED;
		char kind = *p++;
		struct copied c;
		if (kind == LOG_FILE) {
			memcpy(&c, p, sizeof(c));
			p += sizeof(c);
		}
		if (kind != LOG_UP) {
			if (*p)
				push(path, &n, p); /* it fitted during the copy */
			p += strlen(p) + 1;
		}
		if (kind == LOG_DIR)
			continue;
		if (kind == LOG_FILE) {
			struct stat st;
			if (stat(path, &st) != 0) {
				if (errno != ENOENT)
					return -errno;
			} else if (st.st_size != c.size || st.st_mtim.tv_sec != c.mtime.tv_sec ||
			           st.st_mtim.tv_nsec != c.mtime.tv_nsec) {
				left = true;
			} else if (unlink(path) != 0) {
				return -errno;
			}
		} else if (rmdir(path) != 0 && errno != ENOENT) {
			if (errno != ENOTEMPTY && errno != EEXIST)
				return -errno;
			left = true;
		}
		n = (size_t)(strrchr(path, '/') - path);
		path[n] = '\0';
	}
	return left ? -ENOTEMPTY : 0;
}

static int copy_file(fop *op, const char *from, const char *to, const struct stat *st) {
	pthread_mutex_lock(&op->lock);
	op->p.index++;
	if (op->post && !(op->p.index % 32))
		op->post(op->signal);
	snprintf(op->p.item, sizeof(op->p.item), "%s", base_name(from));
	pthread_mutex_unlock(&op->lock);
	op->made = false;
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
	op->created = op->made = true;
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
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		uint64_t ms = (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
		if (op->post && ms - op->reported >= REPORT_MS) {
			op->reported = ms;
			op->post(op->signal);
		}
		pthread_mutex_unlock(&op->lock);
		test_pause(op);
	}
	close(in);
	/* The source, or what this replaces, is deleted after this copy. */
	if (!err && (op->kind == FOP_MOVE || op->kind == FOP_WORK || op->onto != FOP_REFUSE) &&
	        fsync(out) < 0)
		err = -errno;
	if (close(out) != 0 && !err)
		err = -errno;
	return err;
}

static void count(fop *op, uint32_t files, uint64_t bytes, bool copied) {
	pthread_mutex_lock(&op->lock);
	op->p.index += files;
	op->p.done += bytes;
	if (copied)
		op->p.copied += files;
	else
		op->p.skipped += files;
	pthread_mutex_unlock(&op->lock);
}

static void add_copied(fop *op, int files) {
	pthread_mutex_lock(&op->lock);
	op->p.copied += (uint32_t)files;
	pthread_mutex_unlock(&op->lock);
}

/* Brings the file from to the free name to: a move on one drive renames it. */
static int put_file(fop *op, const char *from, const char *to, const struct stat *st) {
	op->renamed = false;
	if (op->kind == FOP_MOVE && !op->across) {
		if (rename(from, to) == 0) {
			op->renamed = true;
			count(op, 1, (uint64_t)st->st_size, true);
			return 0;
		}
		if (errno != EXDEV)
			return -errno;
		op->across = true;
	}
	int err = copy_file(op, from, to, st);
	if (!err)
		add_copied(op, 1);
	else if (op->made && unlink(to) != 0 && errno != ENOENT)
		note(op, &op->p.partial);
	return err;
}

enum question {
	FILES,
	KINDS,
	FOLDERS
};

/* What to do about name, whose place is taken: enum fop_both or a negative errno. */
static int decide(fop *op, const char *name, enum question q) {
	enum fop_both *all = q == FOLDERS ? &op->both_folders : &op->both;
	int both = *all;
	if (both == FOP_ASK) {
		pthread_mutex_lock(&op->lock);
		snprintf(op->p.item, sizeof(op->p.item), "%s", name);
		op->p.asking_kinds = q == KINDS;
		op->p.asking_folder = q == FOLDERS;
		op->p.asking = true;
		if (op->post)
			op->post(op->signal);
		op->answer = FOP_ASK;
		while (op->answer == FOP_ASK && !atomic_load(&op->cancel))
			pthread_cond_wait(&op->answered, &op->lock);
		op->p.asking = false;
		both = op->answer;
		if (op->answer_all)
			*all = op->answer;
		pthread_mutex_unlock(&op->lock);
		if (both == FOP_ASK)
			return -ECANCELED;
	}
	return q == KINDS && both == FOP_OVERWRITE ? FOP_KEEP : both;
}

static int copy_tree(fop *op, const char *src, const char *dst);

static void old_is_at(fop *op, const char *path) {
	pthread_mutex_lock(&op->lock);
	snprintf(op->p.old_left, sizeof(op->p.old_left), "%s", base_name(path));
	pthread_mutex_unlock(&op->lock);
}

/*
 * Replaces the file or folder to by from (st: a file in a folder written into; NULL: the whole
 * source). Until the two names have changed places, a failure leaves the old one where it was.
 */
static int replace(fop *op, const char *from, const char *to, const struct stat *st) {
	struct stat was;
	if (lstat(to, &was) != 0)
		return -errno;
	bool dir = S_ISDIR(was.st_mode);
	int err = beside(to, dir, op->beside);
	if (err)
		return err;
	op->created = false;
	err = st ? put_file(op, from, op->beside, st) : copy_tree(op, from, op->beside);
	bool renamed = op->renamed;
	if (!err && !renamed && atomic_load(&op->cancel))
		err = -ECANCELED;
	if (!err)
		err = beside(to, dir, op->aside);
	if (!err && rename(to, op->aside) != 0)
		err = -errno;
	else if (!err && rename(op->beside, to) != 0) {
		err = -errno;
		if (rename(op->aside, to) != 0)
			old_is_at(op, op->aside);
	}
	if (err) {
		if (renamed) {
			if (rename(op->beside, from) != 0)
				note(op, &op->p.partial);
			add_copied(op, st ? -1 : -(int)(op->p.copied - op->copied_before));
		} else if (op->created) {
			int left = fop_remove_tree(op->beside);
			if (left && left != -ENOENT)
				note(op, &op->p.partial);
		}
		return err;
	}
	if (fop_remove_tree(op->aside) != 0)
		old_is_at(op, op->aside);
	return 0;
}

enum {
	SKIPPED = 1
};

/* Brings a file of the tree to its place. 0, SKIPPED or a negative errno. */
static __attribute__((noinline)) int place_file(
        fop *op, const char *from, const char *to, const struct stat *st) {
	struct stat was;
	if (op->onto != FOP_MERGE)
		return put_file(op, from, to, st);
	if (lstat(to, &was) != 0)
		return errno == ENOENT ? put_file(op, from, to, st) : -errno;
	int what = decide(op, base_name(from), S_ISDIR(was.st_mode) ? KINDS : FILES);
	if (what < 0)
		return what;
	if (what == FOP_SKIP) {
		count(op, 1, (uint64_t)st->st_size, false);
		return SKIPPED;
	}
	if (what == FOP_OVERWRITE)
		return replace(op, from, to, st);
	int err = beside(to, false, op->beside);
	return err ? err : put_file(op, from, op->beside, st);
}

/* The folder from goes to the taken place to: into the folder there, or beside a file, then to
   (*nt bytes) is its new name. 0, SKIPPED or a negative errno. */
static __attribute__((noinline)) int enter_folder(fop *op, const char *from, char *to, size_t *nt) {
	struct stat was;
	if (lstat(to, &was) != 0)
		return -errno;
	if (S_ISDIR(was.st_mode))
		return 0;
	int what = decide(op, base_name(from), KINDS);
	if (what < 0)
		return what;
	if (what == FOP_SKIP) {
		struct fop_scan in;
		int err = fop_scan(from, &in);
		count(op, in.files, in.bytes, false);
		return err ? err : SKIPPED;
	}
	int err = beside(to, true, op->beside);
	if (err)
		return err;
	if (mkdir(op->beside, 0755) != 0)
		return -errno;
	strcpy(to, op->beside);
	*nt = strlen(to);
	return 0;
}

static int copy_at(fop *op, char *from, size_t nf, char *to, size_t nt, unsigned depth) {
	struct stat st;
	const char *name = depth ? base_name(from) : "";
	if (stat(from, &st) != 0)
		return -errno;
	if (!S_ISDIR(st.st_mode)) {
		int err = place_file(op, from, to, &st);
		return err == SKIPPED ? 0 : err ? err : log_add(op, LOG_FILE, &st, name);
	}
	if (depth > FOP_DEPTH_MAX)
		return -ELOOP;
	if (mkdir(to, 0755) != 0) {
		int err = -errno;
		if (err == -EEXIST && op->onto == FOP_MERGE)
			err = enter_folder(op, from, to, &nt);
		if (err)
			return err == SKIPPED ? 0 : err;
	}
	op->created = true;
	unsigned n;
	int err = log_add(op, LOG_DIR, NULL, name);
	if (err)
		return err;
	char **v = names_of(from, &n, &err);
	for (unsigned i = 0; i < n && !err; i++) {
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
	free_names(v, n);
	return err ? err : log_add(op, LOG_UP, NULL, NULL);
}

/* The whole source to dst; what a failure leaves there is the caller's. */
static int copy_tree(fop *op, const char *src, const char *dst) {
	char from[FOP_PATH_MAX], to[FOP_PATH_MAX];
	op->renamed = false;
	if (op->kind == FOP_MOVE && op->onto != FOP_MERGE) {
		if (rename(src, dst) == 0) {
			op->renamed = true;
			count(op, op->item->files, op->item->bytes, true);
			return 0;
		}
		if (errno != EXDEV)
			return -errno;
		op->across = true;
	}
	strcpy(from, src);
	strcpy(to, dst);
	return copy_at(op, from, strlen(from), to, strlen(to), 0);
}

/* Of several entries: the place of this one is taken by was. Sets op->onto, and op->dst when both
   stay. 0, SKIPPED or a negative errno. */
static __attribute__((noinline)) int settle(fop *op, const struct stat *was) {
	struct stat st;
	if (stat(op->src, &st) != 0)
		return -errno;
	bool dir = S_ISDIR(st.st_mode), old_dir = S_ISDIR(was->st_mode);
	int what = FOP_KEEP;
	if (!same_path(op->src, op->dst))
		what = decide(op, base_name(op->src),
		        dir != old_dir || fop_within(op->src, op->dst) ? KINDS
		        : dir                                          ? FOLDERS
		                                                       : FILES);
	else if (op->kind == FOP_MOVE)
		return -EEXIST;
	if (what < 0)
		return what;
	if (what == FOP_SKIP) {
		count(op, op->item->files, op->item->bytes, false);
		return SKIPPED;
	}
	op->onto = what == FOP_INTO ? FOP_MERGE : what == FOP_OVERWRITE ? FOP_REPLACE : FOP_REFUSE;
	if (what != FOP_KEEP)
		return 0;
	int err = beside(op->dst, dir, op->beside);
	if (!err)
		strcpy(op->dst, op->beside);
	return err;
}

static int copy_or_move(fop *op) {
	struct stat st, src;
	bool there = lstat(op->dst, &st) == 0;
	int err = 0;
	if (!there && errno != ENOENT)
		return -errno;
	if (op->onto == FOP_DECIDE) {
		op->onto = FOP_REFUSE;
		if (there) {
			err = settle(op, &st);
			if (err)
				return err == SKIPPED ? 0 : err;
			there = op->onto != FOP_REFUSE;
		}
	}
	if (there && op->onto == FOP_REFUSE)
		return -EEXIST;
	if (fop_within(op->dst, op->src) || (there && fop_within(op->src, op->dst)))
		return -EINVAL;
	if (atomic_load(&op->cancel))
		return -ECANCELED;
	if (stat(op->src, &src) != 0)
		return -errno;
	if (there && op->onto == FOP_MERGE) {
		if (!S_ISDIR(st.st_mode) || !S_ISDIR(src.st_mode))
			return -EEXIST;
		err = copy_tree(op, op->src, op->dst);
	} else if (there && op->onto == FOP_REPLACE) {
		err = replace(op, op->src, op->dst, NULL);
	} else {
		if (there) {
			err = fop_remove_tree(op->dst);
			if (err) {
				old_is_at(op, op->dst);
				return err;
			}
			note(op, &op->p.old_gone);
		}
		op->onto = FOP_REFUSE;
		err = copy_tree(op, op->src, op->dst);
		if (!err && !op->renamed && atomic_load(&op->cancel))
			err = -ECANCELED;
		if (err && op->created) {
			int left = fop_remove_tree(op->dst);
			if (left && left != -ENOENT)
				note(op, &op->p.partial);
		}
	}
	if (!err && op->kind == FOP_MOVE && op->log_len)
		return remove_copied(op);
	return err;
}

static void put(fop *op) {
	if (atomic_fetch_sub(&op->refs, 1) != 1)
		return;
	pthread_cond_destroy(&op->answered);
	pthread_mutex_destroy(&op->lock);
	fop_list_put(op->list);
	if (op->release)
		op->release(op->ctx);
	free(op->log);
	free(op->buf);
	free(op);
}

/* The path of entry i, and where it goes: beside the others when there are several. */
static int set_paths(fop *op, unsigned i) {
	fop_list_path(op->list, i, op->src);
	if (op->list->clipboard) {
		struct fop_item *item = op->list->items + i;
		struct stat st;
		if (lstat(op->src, &st))
			return -errno;
		/* Another program put something else in its place. */
		if (S_ISDIR(st.st_mode) != item->dir || (!item->dir && !S_ISREG(st.st_mode)))
			return -ENOENT;
		if (op->kind != FOP_SCAN) {
			op->kind = item->move ? FOP_MOVE : FOP_COPY;
			op->across = false;
		}
	}
	if (op->list->n == 1 || !op->to[0]) {
		strcpy(op->dst, op->to);
		return 0;
	}
	return snprintf(op->dst, sizeof(op->dst), "%s/%s", op->to, fop_list_name(op->list, i)) >=
	                       (int)sizeof(op->dst)
	               ? -ENAMETOOLONG
	               : 0;
}

static bool reachable(const char *dir) {
	struct stat st;
	return !dir[0] || stat(dir, &st) == 0;
}

static int scan_list(fop *op) {
	struct fop_list *l = op->list;
	int err = op->to[0] ? find_twice(l) : 0;
	for (unsigned i = 0; i < l->n && !err; i++) {
		uint32_t files = op->scan.files, dirs = op->scan.dirs;
		uint64_t bytes = op->scan.bytes;
		struct fop_there was = op->there;
		err = set_paths(op, i);
		if (!err)
			err = look(op->src, op->dst, l->n == 1, &op->scan, &op->there, op);
		if (err == -ENOENT && l->n > 1)
			err = reachable(l->dir) ? 0 : -errno; /* another program deleted it */
		l->items[i].files = op->scan.files - files;
		l->items[i].bytes = op->scan.bytes - bytes;
		if (l->items[i].stays) {
			op->there.stay_files += l->items[i].files - (op->there.both - was.both);
			op->there.stay_bytes += l->items[i].bytes - (op->there.both_bytes - was.both_bytes);
			op->there.stay_dirs += op->scan.dirs - dirs;
		}
	}
	return err;
}

/* Whether after err the other entries would fail too. */
static bool hopeless(const fop *op, int err) {
	return err == -ECANCELED || err == -ENOSPC || err == -ENODEV || err == -EROFS ||
	       err == -ENOMEM || !reachable(op->list->dir) || (op->list->n > 1 && !reachable(op->to));
}

static int work_on(fop *op) {
	if (op->kind != FOP_DELETE)
		return copy_or_move(op);
	struct stat st;
	char p[FOP_PATH_MAX];
	/* Another program put something else in its place. */
	if (op->list->n > 1 && lstat(op->src, &st) == 0 && S_ISDIR(st.st_mode) != op->item->dir)
		return -ENOENT;
	strcpy(p, op->src);
	return remove_at(p, strlen(p), 0, op);
}

static int run_list(fop *op) {
	struct fop_list *l = op->list;
	int first = 0;
	bool first_removing = false;
	for (unsigned i = 0; i < l->n; i++) {
		struct fop_progress was;
		fop_get(op, &was);
		op->item = &l->items[i];
		op->onto = op->each;
		op->copied_before = was.copied;
		op->created = op->made = op->renamed = false;
		op->log_len = 0;
		int err = atomic_load(&op->cancel) ? -ECANCELED : set_paths(op, i);
		if (!err)
			err = work_on(op);
		pthread_mutex_lock(&op->lock);
		bool removing = op->p.removing;
		op->item->skipped = op->p.skipped > was.skipped;
		/* What was left out on purpose is still there. */
		if (l->n > 1 && err == -ENOTEMPTY && removing && op->p.skipped > was.skipped)
			err = 0;
		if (l->n > 1) {
			/* What failed was removed again, unless it went into a folder that was there. */
			if (err && !removing && op->onto != FOP_MERGE)
				op->p.copied = was.copied;
			op->p.removing = false;
			op->p.index = was.index + op->item->files;
			op->p.done = was.done + op->item->bytes;
		}
		pthread_mutex_unlock(&op->lock);
		if (err != -ECANCELED)
			op->item->err = (int16_t)err;
		/* What stops the rest is a better reason than an earlier entry's own fault. */
		bool last = err && hopeless(op, err);
		pthread_mutex_lock(&op->lock);
		if (!err)
			op->p.items_done++;
		else if (!first || last)
			snprintf(op->p.failed, sizeof(op->p.failed), "%s", fop_list_name(l, i));
		pthread_mutex_unlock(&op->lock);
		if (err && (!first || last)) {
			first = err;
			first_removing = removing;
		}
		if (last)
			break;
	}
	if (l->n > 1) {
		pthread_mutex_lock(&op->lock);
		op->p.removing = first_removing;
		pthread_mutex_unlock(&op->lock);
	}
	return first;
}

bool (*fop_begin)(void);
void (*fop_end)(void);

static void *run(void *arg) {
	fop *op = arg;
	const bool told = op->kind != FOP_SCAN && fop_begin, go = !told || fop_begin();
	/* An open folder keeps the card mounted: between two files a PC could take it, with half of
	   the copy on it. */
	DIR *hold = op->kind == FOP_WORK || (op->kind != FOP_SCAN &&
	                                            (op->list->clipboard || on_card(op->list->dir) ||
	                                                    on_card(op->to)))
	                    ? opendir(FW89_FOLDER_CARD)
	                    : NULL;
	int err = !go                    ? -ECANCELED
	          : op->kind == FOP_SCAN ? scan_list(op)
	          : op->kind == FOP_WORK ? op->work(op, op->ctx)
	                                 : run_list(op);
	if (hold)
		closedir(hold);
	pthread_mutex_lock(&op->lock);
	op->p.finished = true;
	if (op->post)
		op->post(op->signal);
	op->p.err = err;
	pthread_mutex_unlock(&op->lock);
	put(op);
	if (told && go)
		fop_end();
	return NULL;
}

fop *fop_start(int kind, const char *src, const char *dst, const struct fop_scan *scan, int prio,
        int *err) {
	return fop_start_onto(kind, src, dst, FOP_REFUSE, FOP_ASK, scan, prio, err);
}

fop *fop_start_onto(int kind, const char *src, const char *dst, enum fop_onto onto,
        enum fop_both both, const struct fop_scan *scan, int prio, int *err) {
	struct fop_list *l = fop_list_of(src, false);
	fop *op = NULL;
	*err = strlen(src) >= FOP_PATH_MAX ? -ENAMETOOLONG : -ENOMEM;
	if (l)
		op = fop_start_list(kind, l, dst, onto, both, scan, prio, err);
	fop_list_put(l);
	return op;
}

static int start(fop *op, int prio);

fop *fop_start_list(int kind, struct fop_list *list, const char *dst, enum fop_onto onto,
        enum fop_both both, const struct fop_scan *scan, int prio, int *err) {
	fop *op = calloc(1, sizeof(*op));
	*err = -ENOMEM;
	if (!op)
		return NULL;
	op->kind = kind;
	op->each = onto;
	op->both = both;
	if (kind != FOP_SCAN) {
		op->p.files = scan->files;
		op->p.total = scan->bytes;
		if (list->n == 1) {
			list->items[0].files = scan->files;
			list->items[0].bytes = scan->bytes;
		}
		for (unsigned i = 0; i < list->n; i++)
			list->items[i].err = FOP_WAITING;
	}
	if (snprintf(op->to, sizeof(op->to), "%s", dst ? dst : "") >= (int)sizeof(op->to)) {
		free(op);
		*err = -ENAMETOOLONG;
		return NULL;
	}
	if (kind != FOP_DELETE && kind != FOP_SCAN && !(op->buf = malloc(CHUNK))) {
		free(op);
		return NULL;
	}
	op->list = fop_list_hold(list);
	*err = start(op, prio);
	return *err ? NULL : op;
}

/* The thread. Without one op is gone. */
static int start(fop *op, int prio) {
	atomic_init(&op->cancel, false);
	atomic_init(&op->refs, 2);
	pthread_mutex_init(&op->lock, NULL);
	pthread_cond_init(&op->answered, NULL);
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
		atomic_store(&op->refs, 1);
		put(op);
	}
	return -r;
}

/* --- Other jobs ------------------------------------------------------------------------------ */

fop *fop_start_work(struct fop_list *list, fop_work work, void (*release)(void *ctx), void *ctx,
        int prio, int *err) {
	fop *op = calloc(1, sizeof(*op));
	if (op)
		op->buf = malloc(CHUNK);
	if (!op || !op->buf) {
		free(op);
		release(ctx);
		*err = -ENOMEM;
		return NULL;
	}
	op->kind = FOP_WORK;
	op->work = work;
	op->release = release;
	op->ctx = ctx;
	op->list = fop_list_hold(list);
	op->p.files = list->n;
	for (unsigned i = 0; i < list->n; i++)
		list->items[i].err = FOP_WAITING;
	*err = start(op, prio);
	return *err ? NULL : op;
}

bool fop_stopped(const fop *op) {
	return atomic_load(&op->cancel);
}

void fop_at(fop *op, const char *item, uint32_t index, uint32_t files) {
	pthread_mutex_lock(&op->lock);
	snprintf(op->p.item, sizeof(op->p.item), "%s", item);
	op->p.index = index;
	op->p.files = files;
	pthread_mutex_unlock(&op->lock);
}

void fop_total(fop *op, uint64_t bytes) {
	pthread_mutex_lock(&op->lock);
	op->p.total = bytes;
	pthread_mutex_unlock(&op->lock);
}

int fop_bring(fop *op, const char *src, const char *dst) {
	struct stat st;
	if (stat(src, &st) != 0)
		return -errno;
	op->made = false;
	/* One of the files of the entry that fop_at() counted. */
	pthread_mutex_lock(&op->lock);
	op->p.index--;
	pthread_mutex_unlock(&op->lock);
	int err = copy_file(op, src, dst, &st);
	if (err && op->made)
		unlink(dst);
	return err;
}

void fop_item_done(fop *op, unsigned i, int err, bool last) {
	pthread_mutex_lock(&op->lock);
	op->list->items[i].err = (int16_t)err;
	if (!err)
		op->p.items_done++;
	else if (!op->p.failed[0] || last)
		snprintf(op->p.failed, sizeof(op->p.failed), "%s", fop_list_name(op->list, i));
	pthread_mutex_unlock(&op->lock);
}

void fop_watch(fop *op, void (*post)(int), int signal) {
	pthread_mutex_lock(&op->lock);
	op->post = post;
	op->signal = signal;
	post(signal);
	pthread_mutex_unlock(&op->lock);
}
void fop_get(fop *op, struct fop_progress *out) {
	pthread_mutex_lock(&op->lock);
	*out = op->p;
	pthread_mutex_unlock(&op->lock);
}

void fop_answer(fop *op, enum fop_both both, bool all) {
	pthread_mutex_lock(&op->lock);
	op->answer = both;
	op->answer_all = all;
	op->p.asking = false;
	pthread_cond_broadcast(&op->answered);
	pthread_mutex_unlock(&op->lock);
}

void fop_cancel(fop *op) {
	pthread_mutex_lock(&op->lock);
	atomic_store(&op->cancel, true);
	pthread_cond_broadcast(&op->answered);
	pthread_mutex_unlock(&op->lock);
}

void fop_drop(fop *op) {
	fop_cancel(op);
	pthread_detach(op->thread);
	put(op);
}

int fop_finish_scan(fop *op, struct fop_scan *out, struct fop_there *there) {
	pthread_join(op->thread, NULL);
	if (out)
		*out = op->scan;
	if (there)
		*there = op->there;
	int err = op->p.err;
	put(op);
	return err;
}

int fop_finish(fop *op) {
	return fop_finish_scan(op, NULL, NULL);
}
