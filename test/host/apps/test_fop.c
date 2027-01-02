/* SPDX-License-Identifier: MIT */
/*
 * apps/files/fop.c on the host: scan, the space a copy needs, free names, copy, move and
 * delete of trees on the operation thread, and that a copy which fails or is cancelled leaves
 * nothing at its destination.
 *
 *   test_fop WORKDIR
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/fs.h>
#include <fw89/system/fop.h>

static int failures;
static char work[256];

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static const char *at(const char *rel) {
	static char buf[4][FOP_PATH_MAX];
	static int i;
	i = (i + 1) % 4;
	snprintf(buf[i], sizeof(buf[i]), "%s/%s", work, rel);
	return buf[i];
}

static void write_file(const char *path, size_t size, unsigned seed) {
	FILE *f = fopen(path, "wb");
	CHECK(f);
	if (!f)
		return;
	for (size_t i = 0; i < size; i++)
		fputc((int)((i * 31 + seed * 7) & 0xFF), f);
	fclose(f);
}

/* Another writer takes the free name before the copy can create it. */
static const char *claim;

/* A file with an advertised size can end early during a copy. */
static bool short_source, fail_sync;

/*
 * A file system that fails: from call number fail_at on (counted from 1 over every call that
 * changes something or reads a file, by the thread of the operation), one call or all of them.
 * With `across`, two folders of the work folder are two drives.
 */
static bool counting, fail_all;
static int calls, fail_at, fail_errno;
static const char *across;

static bool fails(void) {
	if (!counting)
		return false;
	calls++;
	if (!fail_at || calls < fail_at || (calls > fail_at && !fail_all))
		return false;
	errno = fail_errno;
	return true;
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	struct stat st;
	if (fails())
		return -1;
	if (across && !strncmp(from, across, strlen(across)) != !strncmp(to, across, strlen(across))) {
		errno = EXDEV;
		return -1;
	}
	/* As on the phone's drives, a taken name is refused. */
	if (stat(to, &st) == 0) {
		errno = EEXIST;
		return -1;
	}
	return __real_rename(from, to);
}

ssize_t __real_write(int fd, const void *buf, size_t len);
ssize_t __wrap_write(int fd, const void *buf, size_t len) {
	return fails() ? -1 : __real_write(fd, buf, len);
}

int __real_rmdir(const char *path);
int __wrap_rmdir(const char *path) {
	return fails() ? -1 : __real_rmdir(path);
}

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
	va_list ap;
	va_start(ap, flags);
	mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
	va_end(ap);
	return fails() ? -1 : __real_open(path, flags, mode);
}

int __real_fsync(int fd);
int __wrap_fsync(int fd) {
	if (fails())
		return -1;
	if (counting) /* the host's disk takes too long for every one */
		return 0;
	if (!fail_sync)
		return __real_fsync(fd);
	errno = EIO;
	return -1;
}

/* A copy goes no further than its first chunk while this is set. */
static atomic_bool hold_copy;

ssize_t __real_read(int fd, void *buf, size_t len);
ssize_t __wrap_read(int fd, void *buf, size_t len) {
	if (fails())
		return -1;
	while (atomic_load(&hold_copy) && lseek(fd, 0, SEEK_CUR) > 0)
		usleep(100);
	return short_source ? 0 : __real_read(fd, buf, len);
}

static bool card_is_open(void);
static bool card_kept; /* it was open when an operation looked at a path */
int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st) {
	int rc = __real_lstat(path, st);
	card_kept |= card_is_open();
	if (rc < 0 && errno == ENOENT && claim && !strcmp(path, claim)) {
		claim = NULL;
		write_file(path, 10, 9);
		errno = ENOENT;
	}
	return rc;
}

/* Deliver Cancel after the worker deletes the first file, regardless of scheduling. */
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static fop *cancel_after_unlink;

int __real_unlink(const char *path);
static const char *vanishes; /* another program deletes it first */
int __wrap_unlink(const char *path) {
	if (fails())
		return -1;
	if (vanishes && !strcmp(path, vanishes))
		__real_unlink(path);
	int rc = __real_unlink(path);
	pthread_mutex_lock(&gate);
	if (cancel_after_unlink) {
		fop_cancel(cancel_after_unlink);
		cancel_after_unlink = NULL;
	}
	pthread_mutex_unlock(&gate);
	return rc;
}

static bool exists(const char *path) {
	struct stat st;
	return lstat(path, &st) == 0;
}

static bool same_file(const char *a, const char *b) {
	FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
	bool same = fa && fb;
	while (same) {
		int ca = fgetc(fa), cb = fgetc(fb);
		if (ca != cb)
			same = false;
		if (ca == EOF || cb == EOF)
			break;
	}
	if (fa)
		fclose(fa);
	if (fb)
		fclose(fb);
	return same;
}

/* tree/: a.bin (5000), Кино/b.bin (70000), Кино/Пусто/, 宇多田.txt (0) */
static void make_tree(const char *rel) {
	char p[FOP_PATH_MAX];
	mkdir(at(rel), 0755);
	snprintf(p, sizeof(p), "%s/a.bin", at(rel));
	write_file(p, 5000, 1);
	snprintf(p, sizeof(p), "%s/Кино", at(rel));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/Кино/Пусто", at(rel));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/Кино/b.bin", at(rel));
	write_file(p, 70000, 2);
	snprintf(p, sizeof(p), "%s/宇多田.txt", at(rel));
	write_file(p, 0, 3);
}

static bool same_tree(const char *a, const char *b) {
	static const char *const files[] = {"a.bin", "Кино/b.bin", "宇多田.txt"};
	char pa[FOP_PATH_MAX], pb[FOP_PATH_MAX];
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(pa, sizeof(pa), "%s/%s", a, files[i]);
		snprintf(pb, sizeof(pb), "%s/%s", b, files[i]);
		if (!same_file(pa, pb))
			return false;
	}
	snprintf(pb, sizeof(pb), "%s/Кино/Пусто", b);
	struct stat st;
	return stat(pb, &st) == 0 && S_ISDIR(st.st_mode);
}

/* A file that arrives in a folder, and one that changes, after the copy passed them. */
static const char *arrive, *change;

int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode) {
	if (fails())
		return -1;
	if (arrive && strstr(path, "Пусто")) {
		write_file(arrive, 10, 5);
		write_file(change, 5000, 8);
		struct timespec later[2] = {{.tv_sec = 4000000000}, {.tv_sec = 4000000000}};
		CHECK(utimensat(AT_FDCWD, change, later, 0) == 0);
		arrive = NULL;
	}
	return __real_mkdir(path, mode);
}

/* The host lists a folder in no fixed order: the files the hook touches come first. */
static int by_name(const struct dirent **a, const struct dirent **b) {
	return strcmp((*a)->d_name, (*b)->d_name);
}
static struct dirent **sorted;
static int nsorted, isorted;
/* The card's folder, which an operation on the card keeps open (the host has no /card). */
static DIR *card_open;
static unsigned card_opens;
static bool card_is_open(void) {
	return card_open;
}
DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path) {
	if (!strcmp(path, "/card")) {
		card_opens++;
		return card_open = __real_opendir("/");
	}
	DIR *d = __real_opendir(path);
	while (isorted < nsorted)
		free(sorted[isorted++]);
	free(sorted);
	sorted = NULL;
	nsorted = d ? scandir(path, &sorted, NULL, by_name) : 0;
	isorted = 0;
	return d;
}
int __real_closedir(DIR *d);
int __wrap_closedir(DIR *d) {
	if (d == card_open)
		card_open = NULL;
	return __real_closedir(d);
}
struct dirent *__wrap_readdir(DIR *d) {
	static struct dirent e;
	(void)d;
	if (isorted >= nsorted)
		return NULL;
	memcpy(&e, sorted[isorted], sorted[isorted]->d_reclen);
	free(sorted[isorted++]);
	return &e;
}

static int run(int kind, const char *src, const char *dst, struct fop_progress *last) {
	struct fop_scan scan;
	int err = fop_scan(src, &scan);
	if (err)
		return err;
	fop *op = fop_start(kind, src, dst, &scan, 0, &err);
	if (!op)
		return err;
	do {
		fop_get(op, last);
		usleep(1000);
	} while (!last->finished);
	return fop_finish(op);
}

static void test_scan(void) {
	struct fop_scan s;
	make_tree("scan");
	CHECK(fop_scan(at("scan"), &s) == 0);
	int err;
	struct fop_scan async;
	fop *op = fop_start(FOP_SCAN, at("scan"), NULL, NULL, 0, &err);
	CHECK(op && fop_finish_scan(op, &async, NULL) == 0);
	CHECK(async.files == s.files && async.dirs == s.dirs && async.bytes == s.bytes);
	CHECK(async.name_max == s.name_max && !strcmp(async.long_name, s.long_name));
	op = fop_start(FOP_SCAN, at("missing"), NULL, NULL, 0, &err);
	CHECK(op && fop_finish_scan(op, &async, NULL) == -ENOENT);
	CHECK(s.files == 3);
	CHECK(s.dirs == 3);
	CHECK(s.bytes == 75000);
	CHECK(s.name_max == 7);
	CHECK(!strcmp(s.long_name, "宇多田.txt"));
	CHECK(!s.protected);
	CHECK(chmod(at("scan/a.bin"), 0444) == 0);
	CHECK(fop_scan(at("scan"), &s) == 0 && s.protected == 1 && s.files == 3);
	/* As the drives count names: 126 fit on the phone, in Russian too. */
	char russian[300] = "";
	for (int i = 0; i < 100; i++)
		strcat(russian, "Ж");
	CHECK(mkdir(at(russian), 0755) == 0);
	CHECK(fop_scan(at(russian), &s) == 0 && s.name_max == 100);
	CHECK(rmdir(at(russian)) == 0);
	CHECK(fw89_file_name_utf16_units("a😀Ж宇") == 5);
	CHECK(fop_scan(at("scan/a.bin"), &s) == 0);
	CHECK(s.files == 1 && s.dirs == 0 && s.bytes == 5000);
	CHECK(fop_scan(at("missing"), &s) == -ENOENT);

	s = (struct fop_scan){.files = 3, .dirs = 3, .bytes = 75000};
	CHECK(fop_need(&s, 0, 2) == 75000);
	/* 19 blocks of 4096 hold 75000 bytes, plus one per file, plus 2 per folder. */
	CHECK(fop_need(&s, 4096, 2) == (19 + 3 + 6) * 4096ull);
	CHECK(fop_need(&s, 4096, 1) == (19 + 3 + 3) * 4096ull);
	CHECK(fop_remove_tree(at("scan")) == 0);
	CHECK(!exists(at("scan")));
}

static void test_unique(void) {
	char out[FOP_PATH_MAX];
	mkdir(at("u"), 0755);
	CHECK(fop_unique(at("u"), "song.mp3", false, out, sizeof(out)) == 0);
	CHECK(!strcmp(out, at("u/song.mp3")));
	write_file(at("u/song.mp3"), 1, 0);
	CHECK(fop_unique(at("u"), "song.mp3", false, out, sizeof(out)) == 0);
	CHECK(!strcmp(out, at("u/song (2).mp3")));
	write_file(at("u/song (2).mp3"), 1, 0);
	CHECK(fop_unique(at("u"), "song.mp3", false, out, sizeof(out)) == 0);
	CHECK(!strcmp(out, at("u/song (3).mp3")));
	/* A folder's dot is part of its name; so is a leading dot. */
	mkdir(at("u/v1.0"), 0755);
	CHECK(fop_unique(at("u"), "v1.0", true, out, sizeof(out)) == 0);
	CHECK(!strcmp(out, at("u/v1.0 (2)")));
	write_file(at("u/.hidden"), 1, 0);
	CHECK(fop_unique(at("u"), ".hidden", false, out, sizeof(out)) == 0);
	CHECK(!strcmp(out, at("u/.hidden (2)")));
	CHECK(fop_unique(at("u"), "song.mp3", false, out, 8) == -ENAMETOOLONG);
	CHECK(fop_remove_tree(at("u")) == 0);
}

static void test_copy_move_delete(void) {
	struct fop_progress p;
	make_tree("src");
	CHECK(run(FOP_COPY, at("src"), at("copy"), &p) == 0);
	CHECK(same_tree(at("src"), at("copy")));
	CHECK(p.finished && p.err == 0);
	CHECK(p.index == 3 && p.files == 3);
	CHECK(p.done == 75000 && p.total == 75000);

	/* A destination that exists is never written to or removed. */
	mkdir(at("taken"), 0755);
	write_file(at("taken/keep"), 10, 9);
	CHECK(run(FOP_COPY, at("src"), at("taken"), &p) == -EEXIST);
	CHECK(exists(at("taken/keep")) && !exists(at("taken/a.bin")));
	CHECK(run(FOP_COPY, at("src/a.bin"), at("taken/keep"), &p) == -EEXIST);
	CHECK(fop_remove_tree(at("taken")) == 0);

	/* A single file. */
	CHECK(run(FOP_COPY, at("src/Кино/b.bin"), at("b-copy.bin"), &p) == 0);
	CHECK(same_file(at("src/Кино/b.bin"), at("b-copy.bin")));
	CHECK(run(FOP_DELETE, at("b-copy.bin"), NULL, &p) == 0);
	CHECK(!exists(at("b-copy.bin")));

	/* Move on one file system: a rename. */
	CHECK(run(FOP_MOVE, at("copy"), at("moved"), &p) == 0);
	CHECK(!exists(at("copy")));
	CHECK(same_tree(at("src"), at("moved")));

	/* Delete counts the files it removes. */
	CHECK(run(FOP_DELETE, at("moved"), NULL, &p) == 0);
	CHECK(!exists(at("moved")));
	CHECK(p.index == 3);
}

/* A file that something else deletes out of the folder doesn't end the delete. */
static void test_vanished(void) {
	struct fop_progress p;
	static char gone[FOP_PATH_MAX];
	make_tree("going");
	snprintf(gone, sizeof(gone), "%s", at("going/a.bin"));
	vanishes = gone;
	CHECK(run(FOP_DELETE, at("going"), NULL, &p) == 0 && !exists(at("going")));
	vanishes = NULL;
	CHECK(run(FOP_DELETE, at("going"), NULL, &p) == -ENOENT);
}

static void test_collisions(void) {
	struct fop_progress p;
	write_file(at("original"), 10, 9);
	write_file(at("other"), 50, 1);
	claim = at("late");
	CHECK(run(FOP_COPY, at("other"), claim, &p) == -EEXIST);
	CHECK(same_file(at("late"), at("original")));
	write_file(at("taken.bin"), 10, 9);
	CHECK(run(FOP_MOVE, at("other"), at("taken.bin"), &p) == -EEXIST);
	CHECK(exists(at("other")) && same_file(at("taken.bin"), at("original")));
}

static void cancel_removal(const char *dst) {
	struct fop_scan scan;
	int err;
	make_tree("deleting");
	CHECK(fop_scan(at("deleting"), &scan) == 0 && scan.files == 3);
	pthread_mutex_lock(&gate);
	fop *op = fop_start(dst ? FOP_MOVE : FOP_DELETE, at("deleting"), dst, &scan, 0, &err);
	cancel_after_unlink = op;
	pthread_mutex_unlock(&gate);
	CHECK(op && fop_finish(op) == -ECANCELED);
	CHECK(fop_scan(at("deleting"), &scan) == 0 && scan.files == 2);
	CHECK(fop_remove_tree(at("deleting")) == 0);
}

/* Move to another file system (/dev/shm when it is one): a copy, then the source goes. */
static void test_move_across(void) {
	struct fop_progress p;
	char other[FOP_PATH_MAX];
	struct stat a, b;
	snprintf(other, sizeof(other), "/dev/shm/test_fop.%d", (int)getpid());
	if (stat("/dev/shm", &a) != 0 || stat(work, &b) != 0 || a.st_dev == b.st_dev) {
		printf("test_fop: no second file system, move across skipped\n");
		return;
	}
	write_file(at("short-read"), 512, 7);
	short_source = true;
	CHECK(run(FOP_MOVE, at("short-read"), other, &p) == -EIO);
	short_source = false;
	CHECK(exists(at("short-read")) && !exists(other));
	fail_sync = true;
	CHECK(run(FOP_MOVE, at("short-read"), other, &p) == -EIO);
	fail_sync = false;
	CHECK(exists(at("short-read")) && !exists(other));
	if (exists(other))
		CHECK(fop_remove_tree(other) == 0);
	if (exists(at("short-read")))
		CHECK(fop_remove_tree(at("short-read")) == 0);

	CHECK(run(FOP_COPY, at("src"), at("across"), &p) == 0);
	CHECK(run(FOP_MOVE, at("across"), other, &p) == 0);
	CHECK(!exists(at("across")));
	CHECK(same_tree(at("src"), other));
	CHECK(p.done == 75000);
	CHECK(fop_remove_tree(other) == 0);
	cancel_removal(other);
	CHECK(same_tree(at("src"), other));
	CHECK(fop_remove_tree(other) == 0);

	/* What came or changed after its folder was copied stays at the source. */
	CHECK(run(FOP_COPY, at("src"), at("late"), &p) == 0);
	static char came[FOP_PATH_MAX], changed[FOP_PATH_MAX];
	snprintf(came, sizeof(came), "%s", at("late/new.txt"));
	snprintf(changed, sizeof(changed), "%s", at("late/a.bin"));
	change = changed;
	arrive = came;
	CHECK(run(FOP_MOVE, at("late"), other, &p) == -ENOTEMPTY);
	CHECK(!arrive && same_tree(at("src"), other));
	CHECK(exists(came) && exists(changed) && !exists(at("late/Кино")));
	CHECK(!exists(at("late/宇多田.txt")));
	CHECK(fop_remove_tree(other) == 0);
	CHECK(fop_remove_tree(at("late")) == 0);
}

/* A cancelled copy leaves nothing behind, whenever the cancel comes. */
static void test_cancel(void) {
	struct fop_scan scan;
	int cancelled = 0;
	mkdir(at("big"), 0755);
	write_file(at("big/one.bin"), 3 << 20, 4);
	write_file(at("big/two.bin"), 3 << 20, 5);
	CHECK(fop_scan(at("big"), &scan) == 0);
	for (int i = 0; i < 20; i++) {
		int err;
		fop *op = fop_start(FOP_COPY, at("big"), at("big-copy"), &scan, 0, &err);
		CHECK(op);
		if (!op)
			return;
		usleep((useconds_t)(i * 500));
		fop_cancel(op);
		err = fop_finish(op);
		if (err == -ECANCELED) {
			cancelled++;
			CHECK(!exists(at("big-copy")));
		} else {
			CHECK(err == 0);
			CHECK(same_file(at("big/two.bin"), at("big-copy/two.bin")));
			CHECK(fop_remove_tree(at("big-copy")) == 0);
		}
	}
	CHECK(cancelled > 0);
	CHECK(fop_remove_tree(at("big")) == 0);
}

static atomic_int going, begun;
static atomic_bool refused;
static bool begin_hook(void) {
	if (atomic_load(&refused))
		return false;
	atomic_fetch_add(&begun, 1);
	atomic_fetch_add(&going, 1);
	return true;
}
static void end_hook(void) {
	atomic_fetch_sub(&going, 1);
}

/* An app that closes lets go of its copy at once; the thread still removes what it wrote, and fop_end
   comes only then. */
static void test_drop(void) {
	struct fop_scan scan;
	int err;
	fop_begin = begin_hook;
	fop_end = end_hook;
	write_file(at("drop.bin"), 3 << 20, 4);
	CHECK(fop_scan(at("drop.bin"), &scan) == 0);
	pthread_mutex_lock(&gate); /* the thread's clean-up waits here (__wrap_unlink) */
	atomic_store(&hold_copy, true);
	fop *op = fop_start(FOP_COPY, at("drop.bin"), at("drop-copy.bin"), &scan, 0, &err);
	CHECK(op);
	if (op) {
		struct fop_progress p;
		do {
			fop_get(op, &p);
		} while (!p.done);
		fop_drop(op);
	}
	CHECK(atomic_load(&going) == 1);
	atomic_store(&hold_copy, false);
	pthread_mutex_unlock(&gate);
	for (int i = 0; i < 5000 && atomic_load(&going); i++)
		usleep(1000);
	CHECK(!atomic_load(&going) && atomic_load(&begun) == 1);
	CHECK(!exists(at("drop-copy.bin")));
	atomic_store(&refused, true);
	struct fop_progress p;
	CHECK(run(FOP_COPY, at("drop.bin"), at("drop-copy.bin"), &p) == -ECANCELED);
	CHECK(!exists(at("drop-copy.bin")) && atomic_load(&begun) == 1);
	fop_begin = NULL;
	fop_end = NULL;
	usleep(20 * 1000); /* the thread frees op after its unlink */
	CHECK(fop_remove_tree(at("drop.bin")) == 0);
}

/* A copy that fails half way (an unreadable file) removes what it wrote. */
static void test_failure_cleanup(void) {
	struct fop_progress p;
	if (geteuid() == 0) {
		printf("test_fop: root reads any file, failure clean-up skipped\n");
		return;
	}
	make_tree("bad");
	write_file(at("bad/z-locked.bin"), 100, 6);
	chmod(at("bad/z-locked.bin"), 0);
	CHECK(run(FOP_COPY, at("bad"), at("bad-copy"), &p) == -EACCES);
	CHECK(!exists(at("bad-copy")));
	chmod(at("bad/z-locked.bin"), 0644);
	CHECK(fop_remove_tree(at("bad")) == 0);
}

/* A PC can't take the card between two files of an operation on it. */
static void test_card_kept(void) {
	struct fop_scan scan = {.files = 1};
	int err;
	write_file(at("one"), 10, 1);
	const struct {
		int kind;
		const char *src, *dst;
		bool card;
	} ops[] = {{FOP_COPY, at("one"), "/card/none/one", true},
	        {FOP_COPY, "/card/none/one", at("two"), true},
	        {FOP_DELETE, "/card/none/one", NULL, true},
	        {FOP_COPY, at("one"), "/cards/none/one", false}};
	for (unsigned i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
		card_opens = 0;
		card_kept = false;
		fop *op = fop_start(ops[i].kind, ops[i].src, ops[i].dst, &scan, 0, &err);
		CHECK(op && fop_finish(op) == -ENOENT);
		CHECK(card_opens == ops[i].card && card_kept == ops[i].card && !card_open);
	}
	CHECK(unlink(at("one")) == 0);
}

/* rel/d/d/.../d with `levels` folders below rel and a file at the bottom; its path in out. */
static void make_chain(const char *rel, int levels, char *out) {
	size_t n = (size_t)snprintf(out, FOP_PATH_MAX, "%s", at(rel));
	mkdir(out, 0755);
	for (int i = 0; i < levels; i++) {
		n += (size_t)snprintf(out + n, FOP_PATH_MAX - n, "/d");
		mkdir(out, 0755);
	}
	snprintf(out + n, FOP_PATH_MAX - n, "/f");
	write_file(out, 10, 1);
}

/* Removes what make_chain made, bottom up, without fop's recursion. */
static void unmake_chain(char *path) {
	CHECK(unlink(path) == 0);
	for (char *s; (s = strrchr(path, '/')) && strcmp(path, work);) {
		*s = '\0';
		if (strcmp(path, work))
			CHECK(rmdir(path) == 0);
	}
}

static int start_and_finish(int kind, const char *src, const char *dst) {
	struct fop_scan scan = {.files = 1, .dirs = 1};
	int err;
	fop *op = fop_start(kind, src, dst, &scan, 0, &err);
	return op ? fop_finish(op) : err;
}

/* A crafted card's deep tree stops at FOP_DEPTH_MAX folders instead of overflowing a stack. */
static void test_depth(void) {
	char path[FOP_PATH_MAX];
	struct fop_scan s;
	struct fop_progress p;

	make_chain("deep-ok", FOP_DEPTH_MAX, path);
	CHECK(fop_scan(at("deep-ok"), &s) == 0 && s.files == 1 && s.dirs == FOP_DEPTH_MAX + 1);
	CHECK(run(FOP_COPY, at("deep-ok"), at("deep-ok-copy"), &p) == 0);
	CHECK(run(FOP_DELETE, at("deep-ok-copy"), NULL, &p) == 0);
	CHECK(!exists(at("deep-ok-copy")));
	unmake_chain(path);

	make_chain("deep", 40, path);
	CHECK(fop_scan(at("deep"), &s) == -ELOOP);
	CHECK(start_and_finish(FOP_COPY, at("deep"), at("deep-copy")) == -ELOOP);
	CHECK(!exists(at("deep-copy")));
	CHECK(start_and_finish(FOP_DELETE, at("deep"), NULL) == -ELOOP);
	CHECK(fop_remove_tree(at("deep")) == -ELOOP);
	CHECK(exists(path));
	unmake_chain(path);
	CHECK(!exists(at("deep")));
}

/* --- Something has the name already ----------------------------------------------------------- */

static void text(const char *rel, const char *content) {
	FILE *f = fopen(at(rel), "wb");
	CHECK(f);
	if (f) {
		fputs(content, f);
		fclose(f);
	}
}

static bool has(const char *rel, const char *content) {
	char buf[64] = "";
	FILE *f = fopen(at(rel), "rb");
	if (!f)
		return false;
	buf[fread(buf, 1, sizeof(buf) - 1, f)] = 0;
	fclose(f);
	return !strcmp(buf, content);
}

static void folder(const char *rel) {
	CHECK(mkdir(at(rel), 0755) == 0);
}

/* from/M and to/M: x is in both, sub/y too, n and sub/m are new, o and sub/p old; k is a file in one
   and a folder in the other, both ways round (k, l). */
static void two_folders(void) {
	CHECK(!exists(at("two")) || fop_remove_tree(at("two")) == 0);
	folder("two");
	folder("two/from");
	folder("two/to");
	folder("two/from/M");
	folder("two/from/M/sub");
	folder("two/from/M/l");
	text("two/from/M/x", "new x");
	text("two/from/M/n", "new n");
	text("two/from/M/k", "new k");
	text("two/from/M/l/in", "new in");
	text("two/from/M/sub/y", "new y");
	text("two/from/M/sub/m", "new m");
	folder("two/to/M");
	folder("two/to/M/sub");
	folder("two/to/M/k");
	text("two/to/M/x", "old x");
	text("two/to/M/o", "old o");
	text("two/to/M/l", "old l");
	text("two/to/M/k/in", "old in");
	text("two/to/M/sub/y", "old y");
	text("two/to/M/sub/p", "old p");
}

#define NEW_FILES 6

static bool source_whole(void) {
	return has("two/from/M/x", "new x") && has("two/from/M/n", "new n") &&
	       has("two/from/M/k", "new k") && has("two/from/M/l/in", "new in") &&
	       has("two/from/M/sub/y", "new y") && has("two/from/M/sub/m", "new m");
}

static bool old_whole(const char *dir) {
	char p[64];
	static const char *const old[][2] = {{"x", "old x"}, {"o", "old o"}, {"l", "old l"},
	        {"k/in", "old in"}, {"sub/y", "old y"}, {"sub/p", "old p"}};
	for (unsigned i = 0; i < sizeof(old) / sizeof(old[0]); i++) {
		snprintf(p, sizeof(p), "two/to/%s/%s", dir, old[i][0]);
		if (!has(p, old[i][1]))
			return false;
	}
	return true;
}

static bool new_whole(const char *dir) {
	char p[64];
	static const char *const files[][2] = {{"x", "new x"}, {"n", "new n"}, {"k", "new k"},
	        {"l/in", "new in"}, {"sub/y", "new y"}, {"sub/m", "new m"}};
	for (unsigned i = 0; i < NEW_FILES; i++) {
		snprintf(p, sizeof(p), "two/to/%s/%s", dir, files[i][0]);
		if (!has(p, files[i][1]))
			return false;
	}
	return true;
}

static unsigned entries(const char *rel) {
	unsigned n = 0;
	struct dirent **v;
	int c = scandir(at(rel), &v, NULL, NULL);
	for (int i = 0; i < c; i++) {
		n += strcmp(v[i]->d_name, ".") && strcmp(v[i]->d_name, "..");
		free(v[i]);
	}
	if (c >= 0)
		free(v);
	return n;
}

/* Runs over what is there; answers the first question with `answer` and the rest with it too if
   all is set (else counts on). Returns the result; *p is the last state. */
static int onto(int kind, const char *src, const char *dst, enum fop_onto how, enum fop_both both,
        int answer, bool all, struct fop_progress *p, unsigned *asked) {
	struct fop_scan scan;
	int err = fop_scan(src, &scan);
	CHECK(err == 0);
	*asked = 0;
	counting = true;
	calls = 0;
	fop *op = fop_start_onto(kind, src, dst, how, both, &scan, 0, &err);
	CHECK(op);
	for (;;) {
		fop_get(op, p);
		if (p->finished)
			break;
		if (p->asking) {
			++*asked;
			if (answer < 0)
				fop_cancel(op);
			else
				fop_answer(op, answer, all);
		}
		usleep(100);
	}
	err = fop_finish(op);
	counting = false;
	return err;
}

static void test_names(void) {
	struct fop_scan s;
	char out[FOP_PATH_MAX], name[300], want[300];
	CHECK(fop_within("/card/a/b", "/card/a") && fop_within("/card/a", "/card/a"));
	CHECK(fop_within("/card/Кино/b", "/card/кино") && !fop_within("/card/ab", "/card/a"));
	CHECK(!fop_within("/card", "/card/a"));
	folder("names");
	text("names/fine.txt", "");
	CHECK(fop_scan(at("names"), &s) == 0 && !s.bad_name[0]);
	text("names/a:b", "");
	CHECK(fop_scan(at("names"), &s) == 0 && !strcmp(s.bad_name, "a:b"));
	/* A name as long as the phone takes: its number replaces the end, between two letters. */
	name[0] = 0;
	for (int i = 0; i < 122; i++)
		strcat(name, "Ж");
	strcpy(want, name);
	strcat(name, ".mp3");
	want[(126 - 6 - 4) * 2] = 0;
	strcat(want, " (2).mp3");
	char rel[320];
	snprintf(rel, sizeof(rel), "names/%s", name);
	text(rel, "");
	CHECK(fop_unique(at("names"), name, false, out, sizeof(out)) == 0);
	CHECK(!strcmp(strrchr(out, '/') + 1, want) || strlen(want) > 255);
	CHECK(fw89_file_name_utf16_units(strrchr(out, '/') + 1) <= FW89_FILE_NAME_MAX_UTF16_UNITS);
	CHECK(strlen(strrchr(out, '/') + 1) <= 255);
	CHECK(fop_remove_tree(at("names")) == 0);
}

static void test_look(void) {
	struct fop_scan s;
	struct fop_there t;
	int err;
	two_folders();
	CHECK(fop_look(at("two/from/M"), at("two/to/None"), &s, &t) == 0 && t.kind == FOP_NOTHING);
	CHECK(fop_look(at("two/from/M"), at("two/to/M/o"), &s, &t) == 0 && t.kind == FOP_FILE);
	CHECK(fop_look(at("two/from/M/x"), at("two/to/M/x"), &s, &t) == 0 && t.kind == FOP_FILE);
	CHECK(t.old_bytes == 5);
	fop *op = fop_start(FOP_SCAN, at("two/from/M"), at("two/to/M"), NULL, 0, &err);
	CHECK(op && fop_finish_scan(op, &s, &t) == 0);
	CHECK(s.files == NEW_FILES && t.kind == FOP_FOLDER);
	CHECK(t.both == 3 && t.both_bytes == 15); /* x, k, sub/y */
	CHECK(t.old_bytes == 6 * 5 + 1);
}

static void test_onto(void) {
	struct fop_progress p;
	unsigned asked;
	const char *drives[] = {NULL, at("two/to")};
	static char other[FOP_PATH_MAX];
	snprintf(other, sizeof(other), "%s", drives[1]);
	for (int d = 0; d < 2; d++) {
		across = d ? other : NULL;
		for (int kind = FOP_COPY; kind <= FOP_MOVE; kind++) {
			bool move = kind == FOP_MOVE;

			/* Refused. */
			two_folders();
			CHECK(onto(kind, at("two/from/M"), at("two/to/M"), FOP_REFUSE, FOP_ASK, 0, false, &p,
			              &asked) == -EEXIST);
			CHECK(source_whole() && old_whole("M") && entries("two/to") == 1);

			/* Written into, every file of both replaced; a file never replaces a folder. */
			CHECK(onto(kind, at("two/from/M"), at("two/to/M"), FOP_MERGE, FOP_ASK, FOP_OVERWRITE,
			              true, &p, &asked) == 0);
			CHECK(asked == 1 && p.copied == NEW_FILES && !p.skipped && !p.old_left[0]);
			CHECK(has("two/to/M/x", "new x") && has("two/to/M/sub/y", "new y"));
			CHECK(has("two/to/M/n", "new n") && has("two/to/M/sub/m", "new m"));
			CHECK(has("two/to/M/o", "old o") && has("two/to/M/sub/p", "old p"));
			CHECK(has("two/to/M/k/in", "old in") && has("two/to/M/k (2)", "new k"));
			CHECK(has("two/to/M/l", "old l") && has("two/to/M/l (2)/in", "new in"));
			CHECK(entries("two/to/M") == 8 && entries("two/to/M/sub") == 3);
			CHECK(move ? !exists(at("two/from/M")) : source_whole());

			/* Skipped: what is left out stays at the source. */
			two_folders();
			CHECK(onto(kind, at("two/from/M"), at("two/to/M"), FOP_MERGE, FOP_SKIP, 0, false, &p,
			              &asked) == (move ? -ENOTEMPTY : 0));
			CHECK(!asked && p.copied == 2 && p.skipped == 4 && old_whole("M"));
			CHECK(has("two/to/M/n", "new n") && has("two/to/M/sub/m", "new m"));
			CHECK(has("two/from/M/x", "new x") && has("two/from/M/l/in", "new in"));
			CHECK(exists(at("two/from/M/n")) == !move);

			/* Both kept, asked for each. */
			two_folders();
			CHECK(onto(kind, at("two/from/M"), at("two/to/M"), FOP_MERGE, FOP_ASK, FOP_KEEP, false,
			              &p, &asked) == 0);
			CHECK(asked == 4 && p.copied == NEW_FILES && old_whole("M"));
			CHECK(has("two/to/M/x (2)", "new x") && has("two/to/M/sub/y (2)", "new y"));

			/* Cancelled at a question. */
			two_folders();
			CHECK(onto(kind, at("two/from/M"), at("two/to/M"), FOP_MERGE, FOP_ASK, -1, false, &p,
			              &asked) == -ECANCELED);
			CHECK(old_whole("M") && p.copied < NEW_FILES);
			CHECK(!d || source_whole());

			/* Replaced, both ways. */
			for (int how = FOP_REPLACE; how <= FOP_REPLACE_FIRST; how++) {
				two_folders();
				CHECK(onto(kind, at("two/from/M"), at("two/to/M"), how, FOP_ASK, 0, false, &p,
				              &asked) == 0);
				CHECK(!asked && p.copied == NEW_FILES && new_whole("M") && entries("two/to") == 1);
				CHECK(!exists(at("two/to/M/o")) && !p.old_left[0]);
				CHECK(move ? !exists(at("two/from/M")) : source_whole());
			}
			two_folders();
			CHECK(onto(kind, at("two/from/M/x"), at("two/to/M/x"), FOP_REPLACE, FOP_ASK, 0, false,
			              &p, &asked) == 0);
			CHECK(has("two/to/M/x", "new x") && entries("two/to/M") == 5 && p.copied == 1);
			CHECK(exists(at("two/from/M/x")) == !move);
		}
	}
	across = NULL;

	/* A folder doesn't go into itself, nor onto one that it is in. */
	two_folders();
	CHECK(onto(FOP_COPY, at("two/to"), at("two/to/M/to"), FOP_REFUSE, 0, 0, false, &p, &asked) ==
	        -EINVAL);
	CHECK(onto(FOP_MOVE, at("two/to/M"), at("two/to"), FOP_REPLACE, 0, 0, false, &p, &asked) ==
	        -EINVAL);
	CHECK(onto(FOP_COPY, at("two/to/M/x"), at("two/to/M/x"), FOP_REPLACE, 0, 0, false, &p,
	              &asked) == -EINVAL);
	CHECK(old_whole("M") && source_whole());
}

/* The old folder under any name: its own, or a free one beside it. */
static bool old_somewhere(void) {
	return old_whole("M") || old_whole("M (2)") || old_whole("M (3)");
}

/*
 * Every operation onto a folder, with the file system failing at each of its calls in turn, once
 * or from then on (a card pulled out, no room left). Nothing is lost, and nothing is called done
 * that isn't.
 */
static void test_every_failure(void) {
	static char other[FOP_PATH_MAX];
	snprintf(other, sizeof(other), "%s", at("two/to"));
	static const enum fop_onto hows[] = {FOP_MERGE, FOP_REPLACE};
	unsigned runs = 0;
	for (unsigned c = 0; c < 2 * 2 * 2 * 2; c++) {
		int kind = c & 1 ? FOP_MOVE : FOP_COPY;
		enum fop_onto how = hows[c >> 1 & 1];
		across = c & 4 ? other : NULL;
		fail_all = c & 8;
		fail_errno = fail_all ? EIO : ENOSPC;
		for (fail_at = 1;; fail_at++) {
			struct fop_progress p;
			unsigned asked;
			two_folders();
			int err = onto(kind, at("two/from/M"), at("two/to/M"), how, FOP_OVERWRITE, 0, false, &p,
			        &asked);
			if (calls < fail_at) {
				CHECK(err == 0);
				break;
			}
			runs++;
			int before = failures;
			bool complete = has("two/to/M/x", "new x") && has("two/to/M/n", "new n") &&
			                has("two/to/M/sub/y", "new y") && has("two/to/M/sub/m", "new m");
			CHECK(err || p.old_left[0]);
			if (!err || p.removing)
				CHECK(complete && p.copied == NEW_FILES);
			/* Every new file is whole at one of the two places at least. */
			static const char *const names[][3] = {{"x", "x", "new x"}, {"n", "n", "new n"},
			        {"k", "k (2)", "new k"}, {"l/in", "l (2)/in", "new in"},
			        {"sub/y", "sub/y", "new y"}, {"sub/m", "sub/m", "new m"}};
			for (unsigned i = 0; i < NEW_FILES; i++) {
				static const char *const dirs[] = {"to/M", "to/M (2)"};
				char q[64];
				snprintf(q, sizeof(q), "two/from/M/%s", names[i][0]);
				bool found = has(q, names[i][2]);
				for (unsigned j = 0; j < 4 && !found; j++) {
					snprintf(q, sizeof(q), "two/%s/%s", dirs[j & 1], names[i][j >> 1]);
					found = has(q, names[i][2]);
				}
				/* A move's file may wait under its free name when nothing can be renamed back. */
				CHECK(found || (kind == FOP_MOVE && !across && p.partial));
			}
			/* What is there under a new file's name is all of it, or the user hears of it. */
			for (unsigned i = 1; i < NEW_FILES && how == FOP_MERGE; i++) {
				char q[64];
				snprintf(q, sizeof(q), "two/to/M/%s", names[i][1]);
				CHECK(!exists(at(q)) || has(q, names[i][2]) || has(q, "old y") || p.partial);
			}
			if (how == FOP_REPLACE) {
				/* The old folder goes only once the new one has its name. */
				CHECK(complete || old_somewhere());
				if (!complete && !fail_all)
					CHECK(old_whole("M") && (source_whole() || p.partial));
				if (!complete && !old_whole("M"))
					CHECK(p.old_left[0]);
			} else {
				CHECK(has("two/to/M/o", "old o") && has("two/to/M/sub/p", "old p"));
				CHECK(has("two/to/M/k/in", "old in") && has("two/to/M/l", "old l"));
				CHECK(has("two/to/M/x", "old x") || has("two/to/M/x", "new x") ||
				        (p.old_left[0] && has("two/to/M/x (3)", "old x")));
			}
			if (kind == FOP_COPY || (across && err && !p.removing))
				CHECK(source_whole());
			if (failures != before) {
				fprintf(stderr, "case %u, call %d of %d: err %d copied %u left '%s'%s%s\n", c,
				        fail_at, calls, err, (unsigned)p.copied, p.old_left,
				        p.partial ? " partial" : "", p.removing ? " removing" : "");
				break;
			}
		}
	}
	fail_at = 0;
	across = NULL;
	printf("test_fop: %u failures injected\n", runs);
	CHECK(fop_remove_tree(at("two")) == 0);
}

/* --- Several entries in one operation ------------------------------------------------------- */

/* many/from: a, b, c (3 bytes each) and D with d1, d2; many/to is empty. */
static void many_folder(void) {
	fop_remove_tree(at("many"));
	mkdir(at("many"), 0755);
	mkdir(at("many/from"), 0755);
	mkdir(at("many/from/D"), 0755);
	mkdir(at("many/to"), 0755);
	text("many/from/a", "n:a");
	text("many/from/b", "n:b");
	text("many/from/c", "n:c");
	text("many/from/D/d1", "n:1");
	text("many/from/D/d2", "n:2");
}

/* The same with an a, a b and a D/d1 at the destination. */
static void many_taken(void) {
	many_folder();
	mkdir(at("many/to/D"), 0755);
	text("many/to/a", "old a");
	text("many/to/b", "old b");
	text("many/to/D/d1", "old 1");
	text("many/to/D/own", "own");
}

static struct fop_list *many_list(const char *dir) {
	struct fop_list *l = fop_list_new(at(dir));
	CHECK(l && !fop_list_add(l, "D", true) && !fop_list_add(l, "a", false) &&
	        !fop_list_add(l, "b", false) && !fop_list_add(l, "c", false));
	return l;
}

struct answer {
	enum fop_both both;
	bool all;
};

/* Scans and runs L as Files does; the questions get answers[] in turn, then a cancel. */
static int several(int kind, struct fop_list *l, const char *to, const struct answer *answers,
        unsigned n, struct fop_progress *p, unsigned *asked) {
	struct fop_scan scan;
	struct fop_there there;
	char dst[FOP_PATH_MAX];
	int err;
	snprintf(dst, sizeof(dst), "%s", to);
	*asked = 0;
	fop *op = fop_start_list(FOP_SCAN, l, kind == FOP_DELETE ? NULL : dst, FOP_REFUSE, FOP_ASK, NULL,
	        0, &err);
	CHECK(op && fop_finish_scan(op, &scan, &there) == 0);
	calls = 0;
	counting = true;
	op = fop_start_list(kind, l, kind == FOP_DELETE ? NULL : dst, FOP_DECIDE, FOP_ASK, &scan, 0,
	        &err);
	CHECK(op);
	for (;;) {
		fop_get(op, p);
		if (p->finished)
			break;
		if (p->asking) {
			unsigned i = (*asked)++;
			if (i < n)
				fop_answer(op, answers[i].both, answers[i].all);
			else
				fop_cancel(op);
			while (p->asking && !p->finished && i >= n)
				fop_get(op, p);
		}
		usleep(200);
	}
	err = fop_finish(op);
	counting = false;
	return err;
}

/* Queued in the Clipboard: what changed since goes as it is now, what is gone or something else now is
 * named, and the others go. */
static void test_queued(void) {
	static char to[FOP_PATH_MAX];
	struct fop_progress p;
	unsigned asked;
	snprintf(to, sizeof(to), "%s", at("many/to"));
	many_folder();
	struct fop_list *l = fop_list_new("");
	static const char *const names[] = {"many/from/a", "many/from/b", "many/from/c", "many/from/D"};
	for (unsigned i = 0; i < 4; i++)
		CHECK(!fop_list_add(l, at(names[i]), i == 3));
	l->clipboard = true;
	l->items[0].move = true;
	text("many/from/a", "longer than it was");
	CHECK(unlink(at("many/from/b")) == 0);
	CHECK(unlink(at("many/from/c")) == 0 && mkdir(at("many/from/c"), 0755) == 0);
	CHECK(several(FOP_COPY, l, to, NULL, 0, &p, &asked) == -ENOENT);
	CHECK(!asked && p.items_done == 2 && !strcmp(p.failed, "b"));
	CHECK(l->items[1].err == -ENOENT && l->items[2].err == -ENOENT);
	CHECK(has("many/to/a", "longer than it was") && !has("many/from/a", "longer than it was"));
	CHECK(has("many/to/D/d1", "n:1") && has("many/from/D/d1", "n:1"));
	fop_list_put(l);
}

static void test_several(void) {
	struct fop_progress p;
	struct fop_scan s;
	struct fop_there t;
	unsigned asked;
	int err;
	static char to[FOP_PATH_MAX];
	snprintf(to, sizeof(to), "%s", at("many/to"));

	/* What the scan says of all of them, and of what is there. */
	many_taken();
	CHECK(chmod(at("many/from/c"), 0444) == 0);
	struct fop_list *l = many_list("many/from");
	CHECK(!fop_list_add(l, "gone", false));
	fop *op = fop_start_list(FOP_SCAN, l, to, FOP_REFUSE, FOP_ASK, NULL, 0, &err);
	CHECK(op && fop_finish_scan(op, &s, &t) == 0);
	CHECK(s.files == 5 && s.dirs == 1 && s.bytes == 15 && s.protected == 1);
	CHECK(t.both == 3 && t.both_bytes == 9 && t.folders == 1 && !l->twice);
	CHECK(l->items[0].files == 2 && l->items[0].bytes == 6 && l->items[4].files == 0);
	fop_list_put(l);

	/* Two names a drive takes for one. */
	l = fop_list_new(at("many/from"));
	fop_list_add(l, "Ärger", true);
	fop_list_add(l, "b", false);
	fop_list_add(l, "ärger", false);
	op = fop_start_list(FOP_SCAN, l, to, FOP_REFUSE, FOP_ASK, NULL, 0, &err);
	CHECK(op && fop_finish_scan(op, &s, &t) == 0 && l->twice);
	CHECK(fw89_name_equals(fop_list_name(l, l->twice_at), "Ärger"));
	fop_list_put(l);

	for (int d = 0; d < 2; d++) {
		across = d ? to : NULL;
		for (int kind = FOP_COPY; kind <= FOP_MOVE; kind++) {
			bool move = kind == FOP_MOVE;

			many_folder();
			l = many_list("many/from");
			CHECK(several(kind, l, to, NULL, 0, &p, &asked) == 0);
			CHECK(!asked && p.items_done == 4 && p.copied == 5 && p.files == 5 && p.index == 5);
			CHECK(p.done == 15 && p.total == 15 && !p.failed[0]);
			CHECK(has("many/to/a", "n:a") && has("many/to/c", "n:c") && has("many/to/D/d2", "n:2"));
			CHECK(entries("many/from") == (move ? 0 : 4) && entries("many/to") == 4);
			fop_list_put(l);

			/* "For all" holds from one entry to the next, and inside the folders. */
			many_taken();
			l = many_list("many/from");
			CHECK(several(kind, l, to, (struct answer[]){{FOP_INTO, false}, {FOP_OVERWRITE, true}},
			              2, &p, &asked) == 0);
			CHECK(asked == 2 && p.items_done == 4 && p.copied == 5);
			CHECK(has("many/to/D/d1", "n:1") && has("many/to/D/own", "own"));
			CHECK(has("many/to/a", "n:a") && has("many/to/b", "n:b"));
			CHECK(entries("many/to") == 4 && entries("many/from") == (move ? 0 : 4));
			fop_list_put(l);

			/* One by one. What is skipped isn't a failure, and a move leaves it. */
			many_taken();
			l = many_list("many/from");
			CHECK(several(kind, l, to,
			              (struct answer[]){{FOP_SKIP, false}, {FOP_KEEP, false}, {FOP_SKIP, false}},
			              3, &p, &asked) == 0);
			CHECK(asked == 3 && p.items_done == 4 && p.copied == 2 && p.skipped == 3);
			CHECK(has("many/to/a", "old a") && has("many/to/a (2)", "n:a"));
			CHECK(has("many/to/b", "old b") && has("many/to/D/d1", "old 1"));
			CHECK(has("many/from/b", "n:b") && has("many/from/D/d1", "n:1"));
			CHECK(exists(at("many/from/a")) == !move);
			fop_list_put(l);

			/* Something skipped inside a folder that was written into. */
			many_taken();
			l = many_list("many/from");
			CHECK(several(kind, l, to, (struct answer[]){{FOP_INTO, true}, {FOP_SKIP, true}}, 2, &p,
			              &asked) == 0);
			CHECK(asked == 2 && p.items_done == 4 && p.copied == 2 && p.skipped == 3);
			CHECK(has("many/from/D/d1", "n:1") && exists(at("many/from/D/d2")) == !move);
			fop_list_put(l);

			/* A folder replaced by a folder. */
			many_taken();
			l = many_list("many/from");
			CHECK(several(kind, l, to,
			              (struct answer[]){{FOP_OVERWRITE, false}, {FOP_OVERWRITE, true}}, 2, &p,
			              &asked) == 0);
			CHECK(entries("many/to/D") == 2 && has("many/to/D/d1", "n:1") && p.copied == 5);
			fop_list_put(l);

			/* Cancelled at the second question: the first entry is done and stays done. */
			many_taken();
			l = many_list("many/from");
			CHECK(several(kind, l, to, (struct answer[]){{FOP_KEEP, false}}, 1, &p, &asked) ==
			        -ECANCELED);
			CHECK(p.items_done == 1 && has("many/to/D (2)/d2", "n:2") && has("many/to/a", "old a"));
			CHECK(!l->items[0].err && l->items[1].err == FOP_WAITING &&
			        l->items[3].err == FOP_WAITING);
			CHECK(has("many/from/a", "n:a") && has("many/from/c", "n:c"));
			fop_list_put(l);

			/* One that is gone doesn't stop the others, and is named. */
			many_folder();
			l = many_list("many/from");
			unlink(at("many/from/a"));
			CHECK(several(kind, l, to, NULL, 0, &p, &asked) == -ENOENT);
			CHECK(p.items_done == 3 && !strcmp(p.failed, "a") && l->items[1].err == -ENOENT);
			CHECK(!l->items[0].err && !l->items[2].err && !l->items[3].err);
			CHECK(entries("many/to") == 3 && !p.partial);
			fop_list_put(l);
		}
		/* No room any more: the rest isn't tried. */
		many_folder();
		l = many_list("many/from");
		across = to;
		fail_errno = ENOSPC;
		fail_all = false;
		fail_at = 20; /* in one of the files after the folder */
		err = several(FOP_COPY, l, to, NULL, 0, &p, &asked);
		fail_at = 0;
		CHECK(err == -ENOSPC && p.items_done >= 1 && p.items_done < 4);
		CHECK(!l->items[0].err && l->items[p.items_done].err == -ENOSPC);
		CHECK(entries("many/to") == p.items_done && !p.partial);
		for (unsigned i = p.items_done + 1; i < 4; i++)
			CHECK(l->items[i].err == FOP_WAITING);
		fop_list_put(l);
	}
	across = NULL;

	/* Into their own folder: each gets a number, without a question. */
	many_folder();
	l = many_list("many/from");
	CHECK(several(FOP_COPY, l, at("many/from"), NULL, 0, &p, &asked) == 0);
	CHECK(!asked && entries("many/from") == 8 && has("many/from/a (2)", "n:a"));
	CHECK(has("many/from/D (2)/d1", "n:1"));
	fop_list_put(l);

	/* A folder among them that the destination is in: only it fails. */
	many_folder();
	l = many_list("many/from");
	CHECK(several(FOP_COPY, l, at("many/from/D"), NULL, 0, &p, &asked) == -EINVAL);
	CHECK(p.items_done == 3 && l->items[0].err == -EINVAL && entries("many/from/D") == 5);
	fop_list_put(l);

	/* Deleted: one is gone, and another is something else by now. */
	many_folder();
	l = many_list("many/from");
	unlink(at("many/from/b"));
	unlink(at("many/from/c"));
	mkdir(at("many/from/c"), 0755);
	CHECK(several(FOP_DELETE, l, NULL, NULL, 0, &p, &asked) == -ENOENT);
	CHECK(p.items_done == 2 && !strcmp(p.failed, "b") && entries("many/from") == 1);
	CHECK(exists(at("many/from/c")) && !exists(at("many/from/D")));
	fop_list_put(l);
}

/* As test_every_failure: a copy and a move of several, each call failing in turn. */
static void test_several_failures(void) {
	static char to[FOP_PATH_MAX];
	static const char *const names[][2] = {
	        {"a", "n:a"}, {"b", "n:b"}, {"c", "n:c"}, {"D/d1", "n:1"}, {"D/d2", "n:2"}};
	unsigned runs = 0;
	snprintf(to, sizeof(to), "%s", at("many/to"));
	for (unsigned c = 0; c < 2 * 2 * 2; c++) {
		int kind = c & 1 ? FOP_MOVE : FOP_COPY;
		across = c & 2 ? to : NULL;
		fail_all = c & 4;
		fail_errno = EIO;
		for (fail_at = 1;; fail_at++) {
			struct fop_progress p;
			unsigned asked;
			many_taken();
			struct fop_list *l = many_list("many/from");
			int err = several(kind, l, to,
			        (struct answer[]){{FOP_INTO, true}, {FOP_OVERWRITE, true}}, 2, &p, &asked);
			bool last = calls < fail_at;
			int before = failures;
			runs++;
			CHECK(!last || !err);
			unsigned done = 0;
			for (unsigned i = 0; i < l->n; i++)
				done += !l->items[i].err;
			CHECK(done == p.items_done && (done == l->n) == !err);
			for (unsigned i = 0; i < 5; i++) {
				char q[64];
				snprintf(q, sizeof(q), "many/from/%s", names[i][0]);
				bool there = has(q, names[i][1]);
				snprintf(q, sizeof(q), "many/to/%s", names[i][0]);
				bool came = has(q, names[i][1]);
				CHECK(there || came || p.partial);
				const struct fop_item *it = &l->items[i < 3 ? i + 1 : 0];
				if (!it->err)
					CHECK(came && there == (kind == FOP_COPY));
			}
			CHECK(has("many/to/D/own", "own"));
			if (failures != before)
				fprintf(stderr, "case %u, call %d of %d: err %d, %u done, failed '%s'\n", c, fail_at,
				        calls, err, (unsigned)p.items_done, p.failed);
			fop_list_put(l);
			if (last || failures != before)
				break;
		}
	}
	fail_at = 0;
	across = NULL;
	printf("test_fop: %u failures injected into operations on several\n", runs);
	CHECK(fop_remove_tree(at("many")) == 0);
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: test_fop WORKDIR\n");
		return 2;
	}
	snprintf(work, sizeof(work), "%s", argv[1]);
	fop_remove_tree(work);
	mkdir(work, 0755);
	test_scan();
	test_unique();
	test_copy_move_delete();
	test_move_across();
	test_vanished();
	test_collisions();
	cancel_removal(NULL);
	test_cancel();
	test_drop();
	test_failure_cleanup();
	test_card_kept();
	test_depth();
	test_names();
	test_look();
	test_onto();
	test_every_failure();
	test_several();
	test_queued();
	test_several_failures();
	CHECK(fop_remove_tree(at("src")) == 0);
	printf("test_fop: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
