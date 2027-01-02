/* SPDX-License-Identifier: MIT */
/* The list of Java programs (sdk/src/jars.c): there at once after a start, right after every
   change of the folders, and never made of a damaged file. Run in an empty folder. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/system/fop.h>
#include <fw89/system/jars.h>
#include <path/changed.h>

#include "../lib/check.h"
#include "jar_icons.h"
#include "sdk_port.h"

static char root[200];
static unsigned jads_read, folders_read;
static const char *broken;  /* opendir() of a path that ends so fails with EIO */
static const char *pull_at; /* at stat() of a path that ends so the card goes */

struct bus *sdk_port_bus(void) {
	return NULL;
}

/* The icons have a test of their own (test_jar_icons.c). */
void jar_icons_load(void) {
}

void jar_icons_prune(uint32_t card, const char *(*path)(const void *ctx, unsigned i), const void *ctx,
        unsigned n) {
	(void)card, (void)path, (void)ctx, (void)n;
}

void jar_icons_dir(const char *dir) {
	(void)dir;
}

static unsigned manifests_read;
static char before[200]; /* the list's first title when the first manifest was read */

/* A jar here is a text file: "name:" and what its manifest says. */
int jar_info(const char *path, const char *jad, struct jar_info *out) {
	FILE *f = fopen(path, "r");
	CHECK(!jad);
	memset(out, 0, sizeof(*out));
	if (f && fscanf(f, "name:%95[^\n]", out->name) != 1)
		out->name[0] = 0;
	if (f)
		fclose(f);
	struct jars l = {0};
	char name[FW89_JAVA_NAME_MAX + 1];
	if (!manifests_read++ && jars_get(&l) && l.n)
		snprintf(before, sizeof(before), "%s", jars_title(&l, 0, name));
	jars_put(&l);
	return f ? 0 : -ENOENT;
}

static bool ends(const char *path, const char *end) {
	size_t n = strlen(path), k = end ? strlen(end) : 0;
	return k && n >= k && !strcmp(path + n - k, end);
}

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
	jads_read += ends(path, ".jad") && mode[0] == 'r';
	return __real_fopen(path, mode);
}

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path);
DIR *__wrap_opendir(const char *path) {
	folders_read++;
	if (ends(path, broken)) {
		errno = EIO;
		return NULL;
	}
	return __real_opendir(path);
}

int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st) {
	if (ends(path, pull_at)) {
		pull_at = NULL;
		jars_card(false, 0);
	}
	return __real_stat(path, st);
}

static const char *at(const char *file) {
	static char path[2][300];
	static unsigned k;
	k ^= 1;
	snprintf(path[k], sizeof(path[k]), "%s/%s", root, file);
	return path[k];
}

/* The file with this text, last written AGE seconds ago. */
static void put_old(const char *file, const char *text, unsigned age) {
	char path[300];
	snprintf(path, sizeof(path), "%s", at(file));
	for (char *p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = 0;
		mkdir(path, 0755);
		*p = '/';
	}
	FILE *f = __real_fopen(path, "w");
	if (!f || fputs(text, f) < 0 || fclose(f) != 0)
		exit(2);
	struct timespec t[2] = {{.tv_sec = time(NULL) - age}, {.tv_sec = time(NULL) - age}};
	utimensat(AT_FDCWD, path, t, 0);
}

static void put(const char *file, const char *text) {
	put_old(file, text, 1000);
}

static struct jars list;

/* "title|title|…" of the list, by path. */
static const char *titles(void) {
	static char all[8 * (JARS_MAX + 20)];
	size_t n = 0;
	all[0] = 0;
	for (unsigned i = 0; i < list.n; i++) {
		struct java_jar j;
		jars_at(&list, i, &j);
		CHECK(!strcmp(j.path, jars_path(&list, i)));
		n += (size_t)snprintf(all + n, sizeof(all) - n, "%s%s", i ? "|" : "", j.title);
	}
	return all;
}

/* Titles after the folders were compared with the list; NULL: there is no list. */
static const char *checked(void) {
	jads_read = manifests_read = 0;
	jars_check();
	CHECK(jars_wait(120000));
	return jars_get(&list) ? titles() : NULL;
}

/* A start: nothing in memory. */
static void start(void) {
	char phone[256], card[256], cache[256];
	jars_put(&list);
	snprintf(phone, sizeof(phone), "%s", at("data"));
	snprintf(card, sizeof(card), "%s", at("card"));
	snprintf(cache, sizeof(cache), "%s", at("cache/deep"));
	jars_roots(phone, card, cache);
}

static void test_kept(void) {
	put("data/Java/a.jar", "a");
	put("data/Java/a.jad", "MIDlet-Name: Alpha\nMIDlet-1: Alpha, , a.Main\n");
	put("data/Java/Beta/b.jar", "b");
	put("data/Java/Beta/b.jad", "Main-Class: Prog\n");
	start();
	CHECK(!jars_get(&list) && !list.n);
	CHECK(!strcmp(checked(), "b|Alpha") && jads_read == 2);
	struct java_jar j;
	jars_at(&list, 0, &j);
	CHECK(j.folder && j.kind == JAR_CLDC && !strcmp(j.main, "Prog") && !strcmp(j.name, "b"));
	jars_at(&list, 1, &j);
	CHECK(!j.folder && j.kind == JAR_MIDLET && !strcmp(j.main, "a.Main") && !strcmp(j.name, "a"));

	/* The next start has it at once: no folder and no .jad is read. */
	start();
	folders_read = jads_read = 0;
	CHECK(jars_get(&list) && !strcmp(titles(), "b|Alpha"));
	CHECK(!folders_read && !jads_read);
	CHECK(!strcmp(checked(), "b|Alpha") && !jads_read && folders_read);
	CHECK(!jars_newer(&list));
}

static void test_changes(void) {
	uint32_t was = list.generation;
	struct java_jar j;
	put("data/Games/c.jar", "c");
	CHECK(!strcmp(checked(), "c|b|Alpha") && list.generation != was);
	was = list.generation;
	CHECK(!strcmp(checked(), "c|b|Alpha") && list.generation == was);
	/* A .jad comes, is replaced by one as long, and goes. */
	put("data/Games/c.jad", "MIDlet-Name: One\n");
	CHECK(!strcmp(checked(), "One|b|Alpha") && jads_read == 1);
	put_old("data/Games/c.jad", "MIDlet-Name: Two\n", 900);
	CHECK(!strcmp(checked(), "Two|b|Alpha") && jads_read == 1);
	/* The jar alone is replaced: the same row, another icon. */
	jars_at(&list, 0, &j);
	uint32_t stamp = j.stamp;
	put_old("data/Games/c.jar", "d", 900);
	was = list.generation;
	CHECK(!strcmp(checked(), "Two|b|Alpha") && list.generation != was);
	jars_at(&list, 0, &j);
	CHECK(j.stamp != stamp);
	jars_at(&list, 1, &j);
	stamp = j.stamp;
	CHECK(rename(at("data/Games/c.jar"), at("data/Games/z.jar")) == 0);
	CHECK(!strcmp(checked(), "z|b|Alpha"));
	unlink(at("data/Games/z.jar"));
	CHECK(!strcmp(checked(), "b|Alpha"));
	jars_at(&list, 0, &j);
	CHECK(j.stamp == stamp);

	/* Written just now, or by a clock that runs ahead or was never set: it may be written again
	   with the same size and time, so it is read each time. */
	static const int ages[] = {0, -5000, 0x7fffffff};
	for (unsigned i = 0; i < 3; i++) {
		unsigned age = ages[i] == 0x7fffffff ? (unsigned)time(NULL) - 1000 : (unsigned)ages[i];
		put_old("data/Java/new.jar", "n", 1000);
		put_old("data/Java/new.jad", "MIDlet-Name: 1st\n", age);
		struct stat st;
		CHECK(stat(at("data/Java/new.jad"), &st) == 0);
		CHECK(!strcmp(checked(), "b|Alpha|1st"));
		put("data/Java/new.jad", "MIDlet-Name: 2nd\n");
		struct timespec t[2] = {st.st_mtim, st.st_mtim};
		utimensat(AT_FDCWD, at("data/Java/new.jad"), t, 0);
		CHECK(!strcmp(checked(), "b|Alpha|2nd"));
		unlink(at("data/Java/new.jar"));
		unlink(at("data/Java/new.jad"));
		CHECK(!strcmp(checked(), "b|Alpha"));
	}
}

/* A name that only the manifest has comes after the list, and the jar is read for it once. */
static void test_names(void) {
	put("data/Games/0.jar", "name:Zero");
	CHECK(!strcmp(checked(), "Zero|b|Alpha") && manifests_read == 1 && !strcmp(before, "0"));
	CHECK(!strcmp(checked(), "Zero|b|Alpha") && !manifests_read);
	start();
	CHECK(jars_get(&list) && !strcmp(titles(), "Zero|b|Alpha"));
	CHECK(!strcmp(checked(), "Zero|b|Alpha") && !manifests_read);
	/* The .jad's wins, one without a name changes nothing. */
	put("data/Games/0.jad", "MIDlet-Name: Nought\n");
	CHECK(!strcmp(checked(), "Nought|b|Alpha") && !manifests_read);
	put("data/Games/0.jad", "MIDlet-Version: 1.0.1\n");
	CHECK(!strcmp(checked(), "Zero|b|Alpha") && manifests_read == 1);
	/* Written by a clock that isn't set: its .jad is read each time, the jar is not. */
	put_old("data/Games/0.jar", "name:Nil", (unsigned)time(NULL) - 1000);
	CHECK(!strcmp(checked(), "Nil|b|Alpha") && manifests_read == 1);
	CHECK(!strcmp(checked(), "Nil|b|Alpha") && !manifests_read && jads_read);
	unlink(at("data/Games/0.jar"));
	unlink(at("data/Games/0.jad"));
	CHECK(!strcmp(checked(), "b|Alpha"));
}

/* While the phone was off, or by the stock firmware: the old list first, then the new one. */
static void test_changed_while_off(void) {
	put("data/Java/off.jar", "x");
	start();
	CHECK(jars_get(&list) && !strcmp(titles(), "b|Alpha"));
	CHECK(!strcmp(checked(), "b|Alpha|off"));
	unlink(at("data/Java/off.jar"));
	CHECK(!strcmp(checked(), "b|Alpha"));
}

static void damage(long where, int with) {
	FILE *f = __real_fopen(at("cache/deep/java.idx"), "r+");
	if (!f)
		exit(2);
	fseek(f, where, where < 0 ? SEEK_END : SEEK_SET);
	int c = fgetc(f);
	fseek(f, -1, SEEK_CUR);
	fputc(with < 0 ? c ^ 0x20 : with, f);
	fclose(f);
}

static void test_damaged(void) {
	static const long places[] = {0, 4, 8, 12, 20, 30, 50, -3};
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		damage(places[i], -1);
		start();
		CHECK(!jars_get(&list));
		CHECK(!strcmp(checked(), "b|Alpha"));
		start();
		CHECK(jars_get(&list));
	}
	static const long sizes[] = {0, 10, 24, 70};
	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		CHECK(truncate(at("cache/deep/java.idx"), sizes[i]) == 0);
		start();
		CHECK(!jars_get(&list));
		CHECK(!strcmp(checked(), "b|Alpha"));
	}
	/* The power went between the old file's end and the new one's name. */
	CHECK(rename(at("cache/deep/java.idx"), at("cache/deep/java.idx.tmp")) == 0);
	start();
	CHECK(jars_get(&list) && !strcmp(titles(), "b|Alpha"));
	/* No folder for it, as with /data full or read-only: the list is there all the same. */
	fop_remove_tree(at("cache"));
	put("cache", "a file");
	start();
	CHECK(!jars_get(&list) && !strcmp(checked(), "b|Alpha"));
	unlink(at("cache"));
	CHECK(!strcmp(checked(), "b|Alpha"));
	start();
	CHECK(jars_get(&list));
}

static void test_card(void) {
	put("card/games/k.jar", "k");
	jars_card(true, 7);
	CHECK(!strcmp(checked(), "b|Alpha|k"));
	struct jars mine = list; /* a list in use outlives the card */
	list = (struct jars){0};
	jars_card(false, 0);
	CHECK(jars_newer(&mine) && jars_get(&list) && !strcmp(titles(), "b|Alpha"));
	CHECK(mine.n == 3 && ends(jars_path(&mine, 2), "/k.jar"));
	jars_put(&mine);
	/* The same card: at once. Another one: not before its folders were read. */
	start();
	folders_read = 0;
	pull_at = NULL;
	broken = "/card"; /* its thread can't read it yet */
	jars_card(true, 7);
	CHECK(jars_get(&list) && !strcmp(titles(), "b|Alpha|k"));
	CHECK(jars_wait(120000) && jars_get(&list) && !strcmp(titles(), "b|Alpha|k"));
	broken = NULL;
	jars_card(false, 0);
	jars_wait(120000);
	rename(at("card/games/k.jar"), at("card/games/l.jar"));
	jars_card(true, 8);
	CHECK(jars_wait(120000) && jars_get(&list) && !strcmp(titles(), "b|Alpha|l"));
	/* A card without programs gets the folder for them when Apps opens, not by being put in. */
	jars_card(false, 0);
	fop_remove_tree(at("card"));
	mkdir(at("card"), 0755);
	jars_card(true, 9);
	struct stat st;
	CHECK(!strcmp(checked(), "b|Alpha") && stat(at("card/Java"), &st) < 0);
	jars_open();
	CHECK(jars_wait(120000) && stat(at("card/Java"), &st) == 0);
	/* It goes while it is read: nothing of it stays. */
	put("card/Java/m.jar", "m");
	put("card/Java/n.jar", "n");
	pull_at = "/n.jar";
	CHECK(!strcmp(checked(), "b|Alpha"));
	CHECK(!pull_at);
}

static void test_not_read(void) {
	broken = "/Beta";
	CHECK(!strcmp(checked(), "b|Alpha"));
	/* Never read, and it can't be: an empty list rather than none. */
	fop_remove_tree(at("cache"));
	start();
	CHECK(!strcmp(checked(), ""));
	broken = NULL;
	CHECK(!strcmp(checked(), "b|Alpha"));
}

static void test_told(void) {
	char path[256];
	/* Deleted by Apps: it goes at once, the rest is right. */
	snprintf(path, sizeof(path), "%s", at("data/Java/Beta/b.jar"));
	unlink(path);
	jars_gone(path);
	CHECK(jars_newer(&list) && jars_get(&list) && !strcmp(titles(), "Alpha"));
	CHECK(jars_wait(120000) && jars_get(&list) && !strcmp(titles(), "Alpha"));
	start();
	CHECK(jars_get(&list) && !strcmp(titles(), "Alpha"));
	/* Someone else says what changed: only what is in or above a Java folder matters. */
	folders_read = 0;
	path_changed(at("data/Music/a.mp3"));
	path_changed(at("data/Javanese/a.jar"));
	CHECK(jars_wait(120000) && !folders_read);
	put("data/Java/told.jar", "t");
	path_changed(at("data/Java/told.jar"));
	CHECK(jars_wait(120000) && jars_get(&list) && !strcmp(titles(), "Alpha|told"));
	folders_read = 0;
	path_changed(at("data"));
	CHECK(jars_wait(120000) && folders_read);
}

static void test_many(void) {
	char file[64];
	for (unsigned i = 0; i < JARS_MAX + 20; i++) {
		snprintf(file, sizeof(file), "data/Java/%04u.jar", i);
		put(file, "");
	}
	checked();
	CHECK(list.n == JARS_MAX && manifests_read >= JARS_MAX - 2);
	checked();
	CHECK(!manifests_read);
	start();
	CHECK(jars_get(&list) && list.n == JARS_MAX);
	for (unsigned i = 1; i < list.n; i++)
		CHECK(strcmp(jars_path(&list, i - 1), jars_path(&list, i)) < 0);
}

int main(int argc, char *argv[]) {
	if (argc != 2)
		return 2;
	fop_remove_tree(argv[1]);
	mkdir(argv[1], 0755);
	snprintf(root, sizeof(root), "%s", argv[1]);
	test_kept();
	test_changes();
	test_names();
	test_changed_while_off();
	test_damaged();
	test_card();
	test_not_read();
	test_told();
	test_many();
	jars_put(&list);
	fop_remove_tree(root);
	return check_result("test_jars");
}
