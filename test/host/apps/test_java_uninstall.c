/* SPDX-License-Identifier: MIT */
/* The Java programs' files (apps/j2me/jars.c, apps/apps/uninstall.c): what is found and how it is
   called, and what an uninstall deletes, leaves alone and reports. Run in an empty folder. */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "apps.h"
#include <fw89/system/fop.h>

#include "../lib/check.h"

static char root[200];
static const char *stuck; /* unlink() of a path that ends so fails with stuck_err */
static int stuck_err;

int __real_unlink(const char *path);
int __wrap_unlink(const char *path);
int __wrap_unlink(const char *path) {
	size_t n = strlen(path), k = stuck ? strlen(stuck) : 0;
	if (k && n >= k && !strcmp(path + n - k, stuck)) {
		errno = stuck_err;
		return -1;
	}
	return __real_unlink(path);
}

int java_data_path(const char *path, unsigned i, char *out, size_t len) {
	static const char *const dirs[] = {"rms", "options"};
	const char *file = strrchr(path, '/') + 1;
	if (i > 1)
		return -ENOENT;
	snprintf(out, len, "%s/%s/%.*s", root, dirs[i], (int)strlen(file) - 4, file);
	return 0;
}

static const char *at(const char *file) {
	static char path[2][FW89_JAVA_PATH_MAX + 1];
	static unsigned k;
	k ^= 1;
	snprintf(path[k], sizeof(path[k]), "%s/%s", root, file);
	return path[k];
}

static bool there(const char *file) {
	struct stat st;
	return stat(at(file), &st) == 0;
}

static void put(const char *file, const char *text) {
	char path[FW89_JAVA_PATH_MAX + 1];
	snprintf(path, sizeof(path), "%s", at(file));
	for (char *p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = 0;
		mkdir(path, 0755);
		*p = '/';
	}
	FILE *f = fopen(path, "w");
	if (!f || fputs(text, f) < 0 || fclose(f) != 0)
		exit(2);
}

/* The jar as the scan finds it. */
static struct java_jar found(const char *file) {
	struct java_jar *jars, j = {0};
	int n = jars_scan(at("Java"), false, NULL, &jars);
	for (int i = 0; i < n; i++)
		if (!strcmp(jars[i].path, at(file)))
			j = jars[i];
	free(jars);
	CHECK(j.path[0]);
	return j;
}

static void game(const char *folder) {
	char file[64];
	snprintf(file, sizeof(file), "Java/%s/Игра.jar", folder);
	put(file, "jar");
	snprintf(file, sizeof(file), "Java/%s/Игра.jad", folder);
	put(file, "MIDlet-Name: Моя игра\r\n");
	put("rms/Игра/store", "12345");
	put("rms/Игра/files/a/b", "123");
	put("options/Игра", "12");
}

static void test_names(void) {
	struct java_jar j;
	put("Java/x.jad", "Main-Class: Prog\nMIDlet-Name:   A name\nMIDlet-1: a,b, Main\n");
	CHECK(jar_describe(&j, at("Java/x.jar"), NULL));
	CHECK(!strcmp(j.name, "x") && !strcmp(j.title, "A name") && !strcmp(j.main, "Prog"));
	CHECK(j.kind == JAR_CLDC);
	/* Longer than a title: cut between two letters. */
	put("Java/x.jad", "MIDlet-Name: Очень длинное название одной старой игры, часть вторая\n");
	CHECK(jar_describe(&j, at("Java/x.jar"), NULL));
	CHECK(!strncmp(j.title, "Очень длинное", 25) && jar_utf8(j.title, 100) == (int)strlen(j.title));
	CHECK(strlen(j.title) >= JAR_TITLE_MAX - 3 && !strcmp(j.title + strlen(j.title) - 3, "…"));
	CHECK(j.kind == JAR_MIDLET);
	put("Java/x.jad", "MIDlet-Name: Очень длинное название одной старой игры\n");
	CHECK(jar_describe(&j, at("Java/x.jar"), NULL) && !strstr(j.title, "…"));
	/* Windows-1251 is not shown as it is. */
	put("Java/x.jad", "MIDlet-Name: \xC8\xE3\xF0\xE0\n");
	CHECK(jar_describe(&j, at("Java/x.jar"), NULL) && !strcmp(j.title, "x"));
	put("Java/other.jad", "MIDlet-Name: Other\n");
	CHECK(jar_describe(&j, at("Java/x.jar"), at("Java/other.jad")) && !strcmp(j.title, "Other"));
	CHECK(!jar_describe(&j, "x.jar", NULL) && !jar_describe(&j, "/a/x.zip", NULL));
	CHECK(!jar_describe(&j, "/a/a-name-of-more-than-thirty-nine-bytes.jar", NULL));
}

static void test_scan(void) {
	struct java_jar *jars;
	atomic_bool stop = true;
	fop_remove_tree(at("Java"));
	put("Java/a.jar", "");
	put("Java/In/b.JAR", "");
	put("Java/In/deeper/c.jar", "");
	put("Java/In/readme.txt", "");
	int n = jars_scan(at("Java"), false, NULL, &jars);
	CHECK(n == 2);
	for (int i = 0; i < n; i++)
		CHECK(jars[i].folder == !strcmp(jars[i].name, "b"));
	free(jars);
	CHECK(jars_scan(at("Java"), false, &stop, &jars) == -ECANCELED && !jars);
	CHECK(jars_scan(at("none"), false, NULL, &jars) == 0);
	free(jars);
}

static void test_delete(void) {
	bool gone;
	game("Игра");
	struct java_jar j = found("Java/Игра/Игра.jar");
	CHECK(java_data_size(j.path) == 10);
	CHECK(java_delete(&j, false, &gone) == 0 && gone);
	CHECK(!there("Java/Игра") && !there("rms/Игра") && !there("options/Игра"));
	CHECK(there("Java") && there("rms") && there("options"));
	CHECK(java_data_size(j.path) == 0);
	/* Once more: nothing is left, which is no error; but its folder has gone too, as a card's. */
	CHECK(java_delete(&j, false, &gone) == -ENODEV && !gone);

	/* Another file in the folder stays, and so does the folder. */
	game("Shared");
	put("Java/Shared/photo.png", "mine");
	j = found("Java/Shared/Игра.jar");
	CHECK(java_delete(&j, false, &gone) == 0 && gone);
	CHECK(there("Java/Shared/photo.png") && !there("Java/Shared/Игра.jad"));

	/* A jar right in the Java folder never takes that with it. */
	fop_remove_tree(at("Java"));
	put("Java/lone.jar", "");
	j = found("Java/lone.jar");
	CHECK(java_delete(&j, false, &gone) == 0 && gone && there("Java"));

	game("Игра");
	j = found("Java/Игра/Игра.jar");
	CHECK(java_delete(&j, true, &gone) == 0 && gone);
	CHECK(there("rms/Игра/store") && there("options/Игра") && !there("Java/Игра"));
}

static void test_failures(void) {
	bool gone;
	game("Игра");
	struct java_jar j = found("Java/Игра/Игра.jar");
	stuck = ".jar";
	stuck_err = EROFS;
	CHECK(java_delete(&j, false, &gone) == -EROFS && !gone);
	CHECK(there("Java/Игра/Игра.jad") && there("rms/Игра/store") && there("options/Игра"));
	/* A card pulled in the middle: the first error, and the rest is still tried. */
	stuck = ".jad";
	stuck_err = EIO;
	CHECK(java_delete(&j, false, &gone) == -EIO && gone);
	CHECK(there("Java/Игра/Игра.jad") && !there("rms/Игра"));
	stuck = NULL;
	/* The card is out: what is kept for its programs stays. */
	game("Игра");
	CHECK(rename(at("Java"), at("away")) == 0);
	CHECK(java_delete(&j, false, &gone) == -ENODEV && !gone && there("rms/Игра/store"));
	CHECK(rename(at("away"), at("Java")) == 0);
	/* The jar was deleted elsewhere: the rest goes. */
	CHECK(unlink(at("Java/Игра/Игра.jar")) == 0);
	CHECK(java_delete(&j, false, &gone) == 0 && gone && !there("Java/Игра") && !there("rms/Игра"));
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(root, sizeof(root), "%s", argv[1]);
	fop_remove_tree(root);
	mkdir(root, 0755);
	test_names();
	test_scan();
	test_delete();
	test_failures();
	return check_result("test_java_uninstall");
}
