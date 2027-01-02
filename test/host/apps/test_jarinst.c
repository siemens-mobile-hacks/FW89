/* SPDX-License-Identifier: MIT */
/*
 * Installing .jar files (apps/files/jarinst.c) on the operation thread: what a program's folder and
 * file are called, replacing an installed one, files that can't be installed, and that every
 * call that fails, once or for good (the power), leaves the old program or the new one whole.
 *
 *   test_jarinst WORKDIR
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/picture.h>

#include "jarinst.h"

#include "../lib/check.h"

static char work[200];
static const char *stuck; /* a program that doesn't stop */

/* --- A file system that fails: call fail_at that changes something, or all from there on ------ */

static bool counting, fail_all;
static int calls, fail_at;

static bool fails(void) {
	if (!counting)
		return false;
	calls++;
	if (!fail_at || calls < fail_at || (calls > fail_at && !fail_all))
		return false;
	errno = EIO;
	return true;
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	struct stat st;
	if (fails())
		return -1;
	/* As on the phone's drives, a taken name is refused. */
	if (stat(to, &st) == 0) {
		errno = EEXIST;
		return -1;
	}
	return __real_rename(from, to);
}

int __real_unlink(const char *path);
int __wrap_unlink(const char *path) {
	return fails() ? -1 : __real_unlink(path);
}

int __real_rmdir(const char *path);
int __wrap_rmdir(const char *path) {
	return fails() ? -1 : __real_rmdir(path);
}

int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode) {
	return fails() ? -1 : __real_mkdir(path, mode);
}

static fop *running;      /* while the counter is watched */
static char counted[64]; /* its values when something was written, each once */

static void look_at_counter(void) {
	struct fop_progress p;
	char now[16];
	fop_get(running, &p);
	snprintf(now, sizeof(now), "%u/%u ", (unsigned)p.index, (unsigned)p.files);
	if (!strstr(counted, now))
		strncat(counted, now, sizeof(counted) - strlen(counted) - 1);
}

ssize_t __real_write(int fd, const void *buf, size_t len);
ssize_t __wrap_write(int fd, const void *buf, size_t len) {
	if (running)
		look_at_counter();
	return fails() ? -1 : __real_write(fd, buf, len);
}

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
	va_list ap;
	va_start(ap, flags);
	mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
	va_end(ap);
	return (flags & O_CREAT) && fails() ? -1 : __real_open(path, flags, mode);
}

int __wrap_fsync(int fd);
int __wrap_fsync(int fd) {
	(void)fd;
	return fails() ? -1 : 0;
}

/* --- What the image has ------------------------------------------------------------------------ */

int java_end(const char *path) {
	return stuck && !strcmp(path, stuck) ? -ETIMEDOUT : 0;
}

long fw89_inflate(void *dst, size_t cap, const void *src, size_t len) {
	(void)dst, (void)cap, (void)src, (void)len;
	return -EBADMSG;
}

int fw89_picture_open_from_memory(const void *data, size_t len, const struct fw89_picture_options *o,
        struct fw89_picture **p) {
	(void)data, (void)len, (void)o, (void)p;
	return -EINVAL;
}

void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}

/* --- Jars -------------------------------------------------------------------------------------- */

static const char *at(const char *rel) {
	static char buf[4][FOP_PATH_MAX];
	static int i;
	i = (i + 1) % 4;
	snprintf(buf[i], sizeof(buf[i]), "%s/%s", work, rel);
	return buf[i];
}

static bool there(const char *rel) {
	struct stat st;
	return stat(at(rel), &st) == 0;
}

static void folders(const char *rel) {
	char path[FOP_PATH_MAX];
	snprintf(path, sizeof(path), "%s", at(rel));
	for (char *p = path + strlen(work) + 1; (p = strchr(p, '/')); p++) {
		*p = 0;
		mkdir(path, 0755);
		*p = '/';
	}
}

static void put(const char *rel, const void *data, size_t len) {
	folders(rel);
	FILE *f = fopen(at(rel), "wb");
	if (!f || fwrite(data, 1, len, f) != len || fclose(f) != 0)
		exit(2);
}

static void text(const char *rel, const char *s) {
	put(rel, s, strlen(s));
}

static size_t le(uint8_t *p, uint32_t v, int n) {
	for (int i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> 8 * i);
	return (size_t)n;
}

/* A stored zip with the manifest and, to tell jars apart, a class of pad bytes. Returns its size. */
static size_t make(uint8_t *out, const char *manifest, size_t pad) {
	const char *const names[] = {"META-INF/MANIFEST.MF", "A.class"};
	const size_t sizes[] = {manifest ? strlen(manifest) : 0, pad};
	size_t n = 0, off[2], first = manifest ? 0 : 1;
	for (size_t i = first; i < 2; i++) {
		off[i] = n;
		memset(out + n, 0, 30);
		le(out + n, 0x04034b50, 4);
		le(out + n + 18, (uint32_t)sizes[i], 4);
		le(out + n + 22, (uint32_t)sizes[i], 4);
		le(out + n + 26, (uint32_t)strlen(names[i]), 2);
		memcpy(out + n + 30, names[i], strlen(names[i]));
		n += 30 + strlen(names[i]);
		if (i == 0)
			memcpy(out + n, manifest, sizes[i]);
		else
			memset(out + n, (int)(pad & 0xFF), pad);
		n += sizes[i];
	}
	size_t dir = n;
	for (size_t i = first; i < 2; i++) {
		memset(out + n, 0, 46);
		le(out + n, 0x02014b50, 4);
		le(out + n + 20, (uint32_t)sizes[i], 4);
		le(out + n + 24, (uint32_t)sizes[i], 4);
		le(out + n + 28, (uint32_t)strlen(names[i]), 2);
		le(out + n + 42, (uint32_t)off[i], 4);
		memcpy(out + n + 46, names[i], strlen(names[i]));
		n += 46 + strlen(names[i]);
	}
	size_t len = n - dir;
	memset(out + n, 0, 22);
	le(out + n, 0x06054b50, 4);
	le(out + n + 8, (uint32_t)(2 - first), 2);
	le(out + n + 10, (uint32_t)(2 - first), 2);
	le(out + n + 12, (uint32_t)len, 4);
	le(out + n + 16, (uint32_t)dir, 4);
	return n + 22;
}

static uint8_t jar[65536];

static void midlet(const char *rel, const char *name, const char *vendor, const char *version,
        size_t pad) {
	char mf[400];
	snprintf(mf, sizeof(mf),
	        "Manifest-Version: 1.0\r\nMIDlet-Name: %s\r\nMIDlet-Vendor: %s\r\nMIDlet-Version: %s\r\n"
	        "MIDlet-1: %s, , A\r\n",
	        name, vendor, version, name);
	put(rel, jar, make(jar, mf, pad));
}

/* What is at rel, by the version its manifest names; "" for none or a damaged one. */
static const char *version_at(const char *rel) {
	static struct jar_info info;
	char jad[FOP_PATH_MAX];
	jar_jad(at(rel), jad, sizeof(jad));
	if (!there(rel) || jar_suite(at(rel), NULL, &info))
		return "";
	return info.version;
}

static void clear(void) {
	int err = fop_remove_tree(work);
	if ((err && err != -ENOENT) || mkdir(work, 0755) != 0 || mkdir(at("data"), 0755) != 0 ||
	        mkdir(at("card"), 0755) != 0)
		exit(2);
}

/* --- Installing --------------------------------------------------------------------------------- */

static char data[FOP_PATH_MAX], card[FOP_PATH_MAX];

/* The files, up to a NULL, from one folder; onto the card or the phone. */
static struct jarinst *look(const char *dir, bool to_card, const char *const *files) {
	struct fop_list *list = fop_list_new(at(dir));
	for (; *files; files++)
		CHECK(fop_list_add(list, *files, false) == 0);
	struct jarinst *j = jarinst_new(list);
	int err;
	j->roots[0] = data;
	j->roots[1] = card;
	j->root = to_card ? card : data;
	fop *op = fop_start_work(list, jarinst_look, jarinst_put, jarinst_hold(j), 0, &err);
	fop_list_put(list);
	CHECK(op && fop_finish(op) == 0);
	return j;
}

static int run(struct jarinst *j) {
	int err;
	fop *op = fop_start_work(j->list, jarinst_run, jarinst_put, jarinst_hold(j), 0, &err);
	return op ? fop_finish(op) : err;
}

/* One file; its own fault, or how the installation ended. */
static int install(const char *dir, bool to_card, const char *file) {
	struct jarinst *j = look(dir, to_card, (const char *const[]){file, NULL});
	int err = j->items[0].err ? j->items[0].err : run(j);
	jarinst_put(j);
	return err;
}

static void test_names(void) {
	clear();
	midlet("in/chess.jar", "Chess: the game", "A", "1.0", 100);
	text("in/chess.jad", "MIDlet-Name: Chess: the game\nMIDlet-Vendor: A\nMIDlet-Version: 1.0\n");
	CHECK(install("in", false, "chess.jar") == 0);
	CHECK(there("data/Java/Chess_ the game/chess.jar") && there("data/Java/Chess_ the game/chess.jad"));
	CHECK(there("in/chess.jar") && there("in/chess.jad"));

	/* The card's folder as it is written there; a name with ";" and too long for the VM. */
	folders("card/java/x");
	midlet("in/a;very long name of a game which no phone would take as it is.jar", "Long", "A", "1", 10);
	CHECK(install("in", true, "a;very long name of a game which no phone would take as it is.jar") == 0);
	CHECK(there("card/java/Long/a_very long name of a game which no.jar") && !there("card/Java"));

	/* Another program with the same file name gets a number: the saved data is not shared. */
	midlet("in2/CHESS.jar", "Chess: the game", "B", "1.0", 100);
	CHECK(install("in2", true, "CHESS.jar") == 0);
	CHECK(there("card/java/Chess_ the game/CHESS (2).jar"));
	midlet("in3/x.jar", "Chess: the game", "C", "1.0", 100);
	CHECK(install("in3", true, "x.jar") == 0);
	CHECK(there("card/java/Chess_ the game (2)/x.jar"));

	/* A .jad under another name than its jar, and a CLDC program that only the .jad describes. */
	put("in4/real.jar", jar, make(jar, "Manifest-Version: 1.0\r\n", 20));
	text("in4/page.jad", "MIDlet-Name: Tool\nMain-Class: Tool\nMIDlet-Jar-URL: http://x.y/real.jar\n");
	CHECK(install("in4", false, "page.jad") == 0);
	CHECK(there("data/Java/Tool/real.jar") && there("data/Java/Tool/real.jad"));
	CHECK(install("in4", false, "real.jar") == JARINST_NO_MIDLET);

	/* No usable name at all. */
	midlet("in5/....jar", "...", "", "", 10);
	CHECK(install("in5", false, "....jar") == 0);
	CHECK(there("data/Java/Program/Program.jar"));
}

static void test_faults(void) {
	clear();
	size_t n = make(jar, "MIDlet-1: A, , A\r\n", 5000);
	put("in/cut.jar", jar, n - 300);
	put("in/none.jar", jar, make(jar, NULL, 50));
	text("in/empty.jar", "");
	text("in/lost.jad", "MIDlet-Name: Lost\nMIDlet-Jar-URL: lost.jar\n");
	/* The end record is there, but bytes before it are missing. */
	n = make(jar, "MIDlet-1: A, , A\r\n", 5000);
	memmove(jar + 1000, jar + 3000, n - 3000);
	put("in/hole.jar", jar, n - 2000);
	CHECK(install("in", false, "cut.jar") == JARINST_DAMAGED);
	CHECK(install("in", false, "hole.jar") == JARINST_DAMAGED);
	CHECK(install("in", false, "empty.jar") == JARINST_DAMAGED);
	CHECK(install("in", false, "none.jar") == JARINST_NO_MIDLET);
	CHECK(install("in", false, "lost.jad") == -ENOENT);
	CHECK(!there("data/Java"));
}

static void test_replace(void) {
	clear();
	/* Installed on the card by hand, with another file name and no .jad. */
	midlet("card/Games/old chess.jar", "Chess", "A", "1.0", 100);
	midlet("card/Games/other.jar", "Chess", "B", "1.0", 100);
	midlet("in/chess.jar", "Chess", "A", "2.0", 3000);
	struct jarinst *j = look("in", false, (const char *const[]){"chess.jar", NULL});
	CHECK(j->good == 1 && j->replaces == 1);
	CHECK(j->items[0].old && !strcmp(j->items[0].old, at("card/Games/old chess.jar")));
	CHECK(j->items[0].old_version && !strcmp(j->items[0].old_version, "1.0"));
	CHECK(jarinst_need(j, data, 1024) == 0 && jarinst_need(j, card, 1024) >= 3000);
	CHECK(run(j) == 0 && j->installed == 1 && !j->old_left[0]);
	jarinst_put(j);
	CHECK(!strcmp(version_at("card/Games/old chess.jar"), "2.0"));
	CHECK(!there("card/Games/old chess (2).jar") && !there("data/Java"));
	CHECK(!strcmp(version_at("card/Games/other.jar"), "1.0"));

	/* The .jad of the old version doesn't stay beside the new one. */
	text("card/Games/old chess.jad", "MIDlet-Name: Chess\nMIDlet-Vendor: A\nMIDlet-Version: 2.0\n");
	midlet("in/chess.jar", "Chess", "A", "3.0", 200);
	CHECK(install("in", false, "chess.jar") == 0);
	CHECK(!strcmp(version_at("card/Games/old chess.jar"), "3.0") && !there("card/Games/old chess.jad"));

	/* One that runs and doesn't stop stays. */
	char path[FOP_PATH_MAX];
	snprintf(path, sizeof(path), "%s", at("card/Games/old chess.jar"));
	stuck = path;
	midlet("in/chess.jar", "Chess", "A", "4.0", 200);
	CHECK(install("in", false, "chess.jar") == JARINST_STUCK);
	stuck = NULL;
	CHECK(!strcmp(version_at("card/Games/old chess.jar"), "3.0"));
	CHECK(!there("card/Games/old chess.jar.new"));

	/* It went after the question. */
	j = look("in", false, (const char *const[]){"chess.jar", NULL});
	unlink(at("card/Games/old chess.jar"));
	CHECK(run(j) == 0 && !strcmp(version_at("card/Games/old chess.jar"), "4.0"));
	jarinst_put(j);
}

static int run_counted(fop *op, void *j) {
	running = op;
	int err = jarinst_run(op, j);
	running = NULL;
	return err;
}

/* One step for a program, with or without a .jad. */
static void test_counter(void) {
	int err;
	clear();
	midlet("in/a.jar", "A", "V", "1", 100);
	text("in/a.jad", "MIDlet-Name: A\nMIDlet-Vendor: V\n");
	midlet("in/b.jar", "B", "V", "1", 100);
	struct jarinst *j = look("in", false, (const char *const[]){"a.jar", "b.jar", NULL});
	counted[0] = 0;
	fop *op = fop_start_work(j->list, run_counted, jarinst_put, jarinst_hold(j), 0, &err);
	CHECK(op && fop_finish(op) == 0 && !strcmp(counted, "1/2 2/2 "));
	jarinst_put(j);
}

static void test_several(void) {
	clear();
	midlet("in/a.jar", "A", "V", "1", 100);
	text("in/a.jad", "MIDlet-Name: A\nMIDlet-Vendor: V\nMIDlet-Version: 1\nMIDlet-Jar-URL: a.jar\n");
	midlet("in/a-big.jar", "A", "V", "1", 200);
	midlet("in/b.jar", "B", "V", "2", 100);
	text("in/bad.jar", "PK");
	midlet("data/Java/B/b.jar", "B", "V", "1", 100);
	struct jarinst *j = look("in", true,
	        (const char *const[]){"a-big.jar", "a.jad", "a.jar", "b.jar", "bad.jar", NULL});
	CHECK_INT(j->programs, 4);
	CHECK_INT(j->good, 2);
	CHECK_INT(j->replaces, 1);
	CHECK(j->items[1].same && j->items[2].err == JARINST_TWICE && j->items[4].err == JARINST_DAMAGED);
	CHECK(run(j) == JARINST_TWICE);
	CHECK_INT(j->installed, 2);
	CHECK(there("card/Java/A/a-big.jar") && !strcmp(version_at("data/Java/B/b.jar"), "2"));
	/* What isn't done stays marked. */
	CHECK(j->list->items[0].err == 0 && j->list->items[3].err == 0);
	CHECK(j->list->items[1].err && j->list->items[2].err && j->list->items[4].err);
	jarinst_put(j);
}

/* A program as a whole: the .jar of that version that a list would show, anywhere in data. */
struct count {
	int whole, broken;
};

static int count_one(void *ctx, const char *path, bool folder) {
	struct count *c = ctx;
	struct jar_info info;
	(void)folder;
	if (jar_suite(path, NULL, &info))
		c->broken++;
	else
		c->whole++;
	return 0;
}

/* Every call fails in turn, alone or with all that follow. */
static void test_failures(bool replace, bool power) {
	int runs = 0;
	for (int k = 1;; k++) {
		clear();
		midlet("in/chess.jar", "Chess", "A", "2.0", 40000);
		text("in/chess.jad", "MIDlet-Name: Chess\nMIDlet-Vendor: A\nMIDlet-Version: 2.0\n");
		if (replace) {
			midlet("data/Java/Chess/chess.jar", "Chess", "A", "1.0", 100);
			text("data/Java/Chess/chess.jad",
			        "MIDlet-Name: Chess\nMIDlet-Vendor: A\nMIDlet-Version: 1.0\n");
		}
		struct jarinst *j = look("in", false, (const char *const[]){"chess.jar", NULL});
		counting = true;
		fail_all = power;
		calls = 0;
		fail_at = k;
		int err = run(j);
		counting = false;
		bool over = calls < k;
		const char *v = version_at("data/Java/Chess/chess.jar");
		struct count c = {0};
		CHECK(jars_walk(data, false, count_one, &c) == 0);
		CHECK_INT(c.broken, 0);
		if (!err) {
			CHECK(!strcmp(v, "2.0") && there("data/Java/Chess/chess.jad"));
			CHECK(c.whole == 1 || (j->old_left[0] && c.whole == 2) || (j->old_left[0] && c.whole == 1));
		} else if (!power) {
			/* As it was before; a file that couldn't be deleted is nothing a list shows. */
			CHECK(replace ? c.whole == 1 && !strcmp(v, "1.0") && there("data/Java/Chess/chess.jad")
			              : c.whole == 0);
			CHECK(!there("data/Java/Chess/chess (2).jar"));
		} else {
			CHECK(!replace || c.whole >= 1);
		}
		/* A later one works, whatever this one left. */
		CHECK(install("in", false, "chess.jar") == 0);
		CHECK(!there("data/Java/Chess/chess.jar.new") && !there("data/Java/Chess/chess.jad.new"));
		CHECK(!strcmp(version_at("data/Java/Chess/chess.jar"), "2.0"));
		CHECK(there("in/chess.jar") && there("in/chess.jad"));
		jarinst_put(j);
		runs++;
		if (failures) {
			fprintf(stderr, "call %d of %s, %s: %d\n", k, replace ? "a replacement" : "an installation",
			        power ? "and all after it" : "alone", err);
			return;
		}
		if (over)
			break;
	}
	printf("%s, %s: %d failures\n", replace ? "replace" : "install", power ? "power" : "one call",
	        runs - 1);
}

int main(int argc, char *argv[]) {
	if (argc != 2)
		return 2;
	snprintf(work, sizeof(work), "%s", argv[1]);
	snprintf(data, sizeof(data), "%s/data", work);
	snprintf(card, sizeof(card), "%s/card", work);
	test_names();
	test_faults();
	test_replace();
	test_counter();
	test_several();
	for (int i = 0; i < 4 && !failures; i++)
		test_failures(i & 1, i & 2);
	if (!failures)
		fop_remove_tree(work);
	printf("test_jarinst: %s\n", failures ? "FAILED" : "OK");
	return failures != 0;
}
