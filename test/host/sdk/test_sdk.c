/* SPDX-License-Identifier: MIT */
/*
 * sdk/src on the host: an app's settings (persist, share, bad tables), its files on /data (names,
 * replace, steps, recovery), surfaces (clipping, lines), the volume, the version and the names'
 * order (fw89_name_compare, fw89_name_equals).
 *   test_sdk WORKDIR
 */
#include <fw89/archive.h>
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/jars.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/audio.h>
#include <fw89/bus.h>
#include <fw89/canvas.h>
#include <fw89/fs.h>
#include <fw89/media.h>
#include <fw89/runtime.h>
#include <fw89/ui.h>
#include <fw89/settings.h>
#include <fw89/sms.h>
#include <fw89/system/ussd.h>
#include <fw89/version.h>

#include <audiod/audiod.h>
#include <audiod/feed.h>
#include "client_claim.h"
#include <bus/bus.h>
#include <platform/paths.h>
#include <time.h>

#include "check.h"
#include "internal.h"
#include "jar_icons.h"
#include "module.h"
#include "sdk_port.h"

/* The icons have a test of their own (test/host/apps/test_jar_icons.c). */
void jar_icons_load(void) {
}

void jar_icons_prune(uint32_t card, const char *(*path)(const void *ctx, unsigned i), const void *ctx,
        unsigned n) {
	(void)card, (void)path, (void)ctx, (void)n;
}

int jar_info(const char *path, const char *jad, struct jar_info *out) {
	(void)path;
	(void)jad;
	memset(out, 0, sizeof(*out));
	return -ENOENT;
}

void jar_icons_dir(const char *dir) {
	(void)dir;
}

static bool rename_fails; /* as on a full drive */
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	if (!rename_fails)
		return __real_rename(from, to);
	errno = ENOSPC;
	return -1;
}

static char settings_dir[512], apps_dir[512];

static void rm_tree(const char *dir) {
	char cmd[1100];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	CHECK(system(cmd) == 0);
}

static const struct fw89_setting keys[] = {
        {.id = 1, .type = FW89_SETTING_INT, .name = "sort", .min = 0, .max = 2, .default_value = 1},
        {.id = 2, .type = FW89_SETTING_BOOL, .name = "hidden", .default_value = 0},
        {.id = 3, .type = FW89_SETTING_STRING, .name = "last", .string_size = 64, .default_string = "/card"},
};
static const struct fw89_settings_definition files_def = {"files", 1, keys, 3};

static void test_settings(void) {
	fw89_settings *st;
	int32_t value;
	bool flag;
	CHECK_INT(fw89_settings_open(&files_def, &st), 0);
	CHECK(st != NULL);
	if (!st)
		return;
	char buf[64];
	CHECK_INT(fw89_settings_get_int(st, 1, &value), 0);
	CHECK_INT(value, 1);
	CHECK_INT(fw89_settings_get_bool(st, 2, &flag), 0);
	CHECK(!flag);
	CHECK_INT(fw89_settings_get_bool(st, 1, &flag), -EINVAL);
	CHECK_INT(fw89_settings_get_int(st, 9, &value), -ENOENT);
	CHECK_INT(fw89_settings_get_string(st, 3, buf, 2), -ENOSPC);
	fw89_settings_get_string(st, 3, buf, sizeof(buf));
	CHECK_STR(buf, "/card");
	CHECK_INT(fw89_settings_set_int(st, 1, 2), 0);
	CHECK_INT(fw89_settings_set_int(st, 1, 3), -ERANGE);
	CHECK_INT(fw89_settings_set_bool(st, 1, true), -EINVAL);
	CHECK_INT(fw89_settings_set_int(st, 9, 0), -ENOENT);
	CHECK_INT(fw89_settings_set_string(st, 3, "/data/Музыка"), 0);
	CHECK_INT(fw89_settings_set_string(st, 3, "\xff"), -EILSEQ);

	/* A second open shares the values; the file is app-files. */
	fw89_settings *st2;
	fw89_settings_open(&files_def, &st2);
	CHECK(st2 != NULL);
	if (st2) {
		CHECK_INT(fw89_settings_get_int(st2, 1, &value), 0);
		CHECK_INT(value, 2);
		fw89_settings_close(st2);
	}
	char path[600];
	snprintf(path, sizeof(path), "%s/app-files", settings_dir);
	CHECK(access(path, F_OK) == 0);
	fw89_settings_close(st);

	/* Reopened: the values come from the file. */
	fw89_settings_open(&files_def, &st);
	CHECK(st != NULL);
	if (st) {
		CHECK_INT(fw89_settings_get_int(st, 1, &value), 0);
		CHECK_INT(value, 2);
		fw89_settings_get_string(st, 3, buf, sizeof(buf));
		CHECK_STR(buf, "/data/Музыка");
		CHECK_INT(fw89_settings_reset(st), 0);
		CHECK_INT(fw89_settings_get_int(st, 1, &value), 0);
	CHECK_INT(value, 1);
		fw89_settings_close(st);
	}

	static const struct fw89_settings_definition bad_name = {"no.dots", 1, keys, 3};
	static const struct fw89_settings_definition long_name = {"a-name-over-twenty-chars", 1, keys, 3};
	static const struct fw89_setting bad_key[] = {{.id = 1, .type = 9, .name = "x"}};
	static const struct fw89_settings_definition bad_type = {"badtype", 1, bad_key, 1};
	errno = 0;
	CHECK(fw89_settings_open(&bad_name, &st) == -EINVAL && !st);
	CHECK(fw89_settings_open(&long_name, &st) == -EINVAL && !st);
	CHECK(fw89_settings_open(&bad_type, &st) == -EINVAL && !st);
	CHECK(fw89_settings_open(NULL, &st) == -EINVAL && !st);

	/* Module memory can be reused for a different definition after close. */
	char name[20];
	struct fw89_setting key = keys[0];
	struct fw89_settings_definition recycled = {name, 1, &key, 1};
	for (unsigned i = 0; i < 32; i++) {
		snprintf(name, sizeof(name), "recycled%u", i);
		key.default_value = i % 3;
		fw89_settings_open(&recycled, &st);
		CHECK(st != NULL);
		CHECK(!fw89_settings_get_int(st, 1, &value) && value == key.default_value);
		fw89_settings_close(st);
	}
}

static bool ends_ok(const char *tmp, void *ctx) {
	(void)ctx;
	char buf[16] = {0};
	int fd = open(tmp, O_RDONLY);
	ssize_t n = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : -1;
	if (fd >= 0)
		close(fd);
	return n > 0 && buf[n - 1] == '.';
}

static void read_file(
        const char *path, bool (*valid)(const char *, void *), char *buf, size_t len) {
	memset(buf, 0, len);
	int fd = fw89_file_open_legacy(path, valid, NULL);
	CHECK(fd >= 0);
	if (fd >= 0) {
		CHECK(read(fd, buf, len - 1) >= 0);
		close(fd);
	}
}

static const char *caller; /* whose code calls, for fw89_app_get_path */
bool module_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]) {
	CHECK(addr != 0);
	snprintf(id, MODULE_ID_SIZE, "%s", caller ? caller : "");
	return caller != NULL;
}

static void put(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	CHECK(f && fputs(text, f) >= 0);
	if (f)
		fclose(f);
}

static void holds(const char *path, const char *text) {
	char buf[64] = "";
	CHECK(fw89_file_read_all(path, buf, sizeof(buf) - 1) == (int)strlen(text));
	CHECK_STR(buf, text);
}

/* Each app's own folder, and what SDK 1.0 kept beside the others' files. */
static enum fw89_card_state card_state;
enum fw89_card_state fw89_card_get_state(void) {
	return card_state;
}

static void test_app_folders(void) {
	char path[600], old[600], want[600];
	struct stat sb;
#define OWN(name) fw89_app_path_of("own", name, path, sizeof(path))
#define AT(tail)  (snprintf(want, sizeof(want), "%s/own%s", apps_dir, tail), !strcmp(path, want))
	CHECK(OWN("") == 0 && AT("") && !stat(path, &sb) && S_ISDIR(sb.st_mode));
	CHECK(OWN("a/b/c.txt") == 0 && AT("/a/b/c.txt") && stat(path, &sb) != 0);
	CHECK_INT(fw89_file_replace(path, "deep", 4), 0);
	holds(path, "deep");
	CHECK(OWN("x/y/") == 0 && AT("/x/y") && !stat(path, &sb) && S_ISDIR(sb.st_mode));
	static const char *const bad[] = {"/", "/a", "a//b", "a//", ".", "..", "../b", "a/../b", "a/.",
	        "a\\b"};
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		CHECK(OWN(bad[i]) == -EINVAL && !path[0]);
	CHECK_INT(OWN(NULL), -EINVAL);
	CHECK_INT(fw89_app_path_of("../own", "a", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_app_path_of("..", "a", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_app_path_of("own", "a", path, 0), -EINVAL);
	CHECK_INT(OWN("a/b/c.txt/d"), -ENOTDIR);

	/* A package of SDK 1.0 finds its files under their old names, and keeps new ones there, until
	   the app's own folder is made. */
	snprintf(old, sizeof(old), "%s/notes.3.txt", apps_dir);
	put(old, "note");
	caller = "notes";
#define OLD(name) fw89_app_get_file_path("notes", name, path, sizeof(path))
	CHECK(OLD("3.txt") == 0 && !strcmp(path, old) && !access(old, F_OK));
	snprintf(want, sizeof(want), "%s/notes.4.txt", apps_dir);
	CHECK(OLD("4.txt") == 0 && !strcmp(path, want));
	CHECK_INT(fw89_file_replace(path, "new", 3), 0);
	CHECK(fw89_app_get_path("", path, sizeof(path)) == 0 && access(old, F_OK) && access(want, F_OK));
	snprintf(want, sizeof(want), "%s/notes/4.txt", apps_dir);
	CHECK(OLD("4.txt") == 0 && !strcmp(path, want));
	holds(path, "new");
	CHECK_INT(OLD("3.txt"), 0);
	holds(path, "note");
	caller = NULL;
	snprintf(old, sizeof(old), "%s/list.a", apps_dir);
	put(old, "fw");
	CHECK_INT(fw89_app_get_file_path("list", "a", path, sizeof(path)), 0);
	CHECK(access(old, F_OK));
	holds(path, "fw");

	/* The caller's folder; the firmware's own code has none. */
	CHECK(fw89_app_get_path("a", path, sizeof(path)) == -ENOTSUP && !path[0]);
	caller = "own";
	CHECK(fw89_app_get_path("a/b/", path, sizeof(path)) == 0 && AT("/a/b"));
	CHECK(fw89_app_get_path("../other/a", path, sizeof(path)) == -EINVAL && !path[0]);
	caller = NULL;

	/* A file, a folder and a replacement cut between its two steps move; a second look and a
	   newer file leave what is there. */
	snprintf(old, sizeof(old), "%s/own.state", apps_dir);
	put(old, "old");
	CHECK(OWN("state") == 0 && AT("/state") && access(old, F_OK));
	holds(path, "old");
	put(old, "stray");
	CHECK(OWN("state") == 0 && !access(old, F_OK));
	holds(path, "old");
	unlink(old);
	snprintf(old, sizeof(old), "%s/own.cache", apps_dir);
	CHECK_INT(mkdir(old, 0777), 0);
	snprintf(old, sizeof(old), "%s/own.cache/1", apps_dir);
	put(old, "one");
	CHECK(OWN("cache/1") == 0 && AT("/cache/1"));
	holds(path, "one");
	snprintf(old, sizeof(old), "%s/own.cut.~fw", apps_dir);
	put(old, "whole");
	CHECK(OWN("cut") == 0 && AT("/cut") && access(old, F_OK));
	holds(path, "whole");
	snprintf(old, sizeof(old), "%s/own.both.~fw", apps_dir);
	put(old, "new");
	snprintf(old, sizeof(old), "%s/own.both", apps_dir);
	put(old, "kept");
	CHECK(OWN("both") == 0 && access(old, F_OK));
	holds(path, "kept");

	/* All of them as the folder is made, and as it is asked for after a cut. */
	snprintf(old, sizeof(old), "%s/many.1", apps_dir);
	put(old, "1");
	snprintf(old, sizeof(old), "%s/many.2.txt", apps_dir);
	put(old, "2");
	CHECK_INT(fw89_app_path_of("many", "other", path, sizeof(path)), 0);
	snprintf(path, sizeof(path), "%s/many/1", apps_dir);
	holds(path, "1");
	snprintf(path, sizeof(path), "%s/many/2.txt", apps_dir);
	holds(path, "2");
	snprintf(old, sizeof(old), "%s/many.3", apps_dir);
	put(old, "3");
	CHECK_INT(fw89_app_path_of("many", "", path, sizeof(path)), 0);
	snprintf(path, sizeof(path), "%s/many/3", apps_dir);
	holds(path, "3");

	/* Small files are in the phone, with a card too. */
	static char card[530];
	snprintf(card, sizeof(card), "%s/card-apps", apps_dir);
	sdk_port_set_card_dir(apps_dir, card);
	card_state = FW89_CARD_MOUNTED;
	CHECK_INT(fw89_app_path_to_read_of("fresh", "sub/a", path, sizeof(path)), 0);
	snprintf(want, sizeof(want), "%s/fresh/sub/a", apps_dir);
	CHECK(!strcmp(path, want) && access(card, F_OK));
	CHECK_INT(fw89_app_path_of("fresh", "sub/a", path, sizeof(path)), 0);
	CHECK(!strcmp(path, want) && access(card, F_OK));

	/* Large ones are on the card, but what is in the phone alone goes on there. */
#define LARGE(id, name) fw89_app_large_path_of(id, name, path, sizeof(path))
#define ON(root, tail)  (snprintf(want, sizeof(want), "%s/%s", root, tail), !strcmp(path, want))
	CHECK(LARGE("big", "cache/a") == 0 && ON(card, "big/cache/a"));
	CHECK_INT(fw89_file_replace(path, "card", 4), 0);
	CHECK(LARGE("big", "") == 0 && ON(card, "big"));
	CHECK(LARGE("many", "1") == 0 && ON(apps_dir, "many/1"));
	CHECK(LARGE("many", "new") == 0 && ON(card, "many/new"));
	snprintf(old, sizeof(old), "%s/flat.a", apps_dir);
	put(old, "flat");
	CHECK(LARGE("flat", "a") == 0 && ON(apps_dir, "flat/a"));
	holds(path, "flat");
	caller = "big";
	CHECK(fw89_app_get_large_path("cache/", path, sizeof(path)) == 0 && ON(card, "big/cache"));
	caller = NULL;
	CHECK(fw89_app_get_large_path("cache/", path, sizeof(path)) == -ENOTSUP && !path[0]);
	card_state = FW89_CARD_NONE;
	CHECK(LARGE("big", "cache/a") == 0 && ON(apps_dir, "big/cache/a"));
	CHECK_INT(fw89_file_replace(path, "phone", 5), 0);
	card_state = FW89_CARD_MOUNTED;
	CHECK(LARGE("big", "cache/a") == 0 && ON(card, "big/cache/a"));
	holds(path, "card");

	/* A small file that SDK 1.1 left on the card moves, whole or cut in its replacement, and never
	   over the phone's. Larger ones and folders stay. */
	snprintf(old, sizeof(old), "%s/small/sub/a", card);
	CHECK_INT(fw89_app_large_path_of("small", "sub/a", path, sizeof(path)), 0);
	put(old, "moved");
	CHECK(fw89_app_path_to_read_of("small", "sub/a", path, sizeof(path)) == 0 &&
	        ON(apps_dir, "small/sub/a") && access(old, F_OK));
	holds(path, "moved");
	put(old, "other");
	CHECK_INT(fw89_app_path_of("small", "sub/a", path, sizeof(path)), 0);
	holds(path, "moved");
	holds(old, "other");
	snprintf(old, sizeof(old), "%s/small/cut.~fw", card);
	put(old, "whole");
	CHECK(fw89_app_path_of("small", "cut", path, sizeof(path)) == 0 && access(old, F_OK));
	holds(path, "whole");
	CHECK(fw89_app_path_of("small", "sub", path, sizeof(path)) == 0);
	static char big[65537];
	snprintf(old, sizeof(old), "%s/small/big", card);
	CHECK_INT(fw89_file_replace(old, big, sizeof(big)), 0);
	CHECK(fw89_app_path_of("small", "big", path, sizeof(path)) == 0 && access(path, F_OK) &&
	        !access(old, F_OK));
	CHECK_INT(fw89_file_replace(old, big, sizeof(big) - 1), 0);
	CHECK(fw89_app_path_of("small", "big", path, sizeof(path)) == 0 && !access(path, F_OK) &&
	        access(old, F_OK));
	if (geteuid()) {
		CHECK_INT(chmod(card, 0500), 0);
		CHECK(LARGE("locked", "a") == 0 && ON(apps_dir, "locked/a"));
		CHECK_INT(chmod(card, 0700), 0);
	}
	card_state = FW89_CARD_NONE;
	/* The state still says there is a card, but nothing is mounted. */
	snprintf(old, sizeof(old), "%s/no-card", apps_dir);
	snprintf(want, sizeof(want), "%s/no-card/apps", apps_dir);
	sdk_port_set_card_dir(old, want);
	card_state = FW89_CARD_MOUNTED;
	CHECK_INT(LARGE("pulled", "a"), 0);
	CHECK(access(old, F_OK) && ON(apps_dir, "pulled/a"));
#undef LARGE
#undef ON
	card_state = FW89_CARD_NONE;
	sdk_port_set_card_dir(NULL, NULL);

	/* What is only read makes no folder, and still finds the old file. */
	CHECK_INT(fw89_app_path_to_read_of("reads", "a", path, sizeof(path)), 0);
	snprintf(want, sizeof(want), "%s/reads", apps_dir);
	CHECK(access(want, F_OK));
	snprintf(old, sizeof(old), "%s/reads.a", apps_dir);
	put(old, "a");
	CHECK_INT(fw89_app_path_to_read_of("reads", "a", path, sizeof(path)), 0);
	holds(path, "a");

	/* A drive that can't be written: the old file is read where it is. The folder's absence is
	   the error of a write, not of the path. */
	if (geteuid()) {
		snprintf(old, sizeof(old), "%s/fixed.a", apps_dir);
		put(old, "fixed");
		CHECK_INT(chmod(apps_dir, 0500), 0);
		CHECK(fw89_app_path_of("fixed", "a", path, sizeof(path)) != 0 || !strcmp(path, old));
		CHECK_INT(chmod(apps_dir, 0700), 0);
		CHECK_INT(fw89_app_path_of("fixed", "a", path, sizeof(path)), 0);
		holds(path, "fixed");
	}
	/* The folder went while the app ran. */
	CHECK_INT(fw89_app_path_of("gone", "sub/a", path, sizeof(path)), 0);
	snprintf(old, sizeof(old), "%s/gone/sub", apps_dir);
	CHECK_INT(rmdir(old), 0);
	CHECK_INT(fw89_file_replace(path, "back", 4), 0);
	holds(path, "back");
#undef OWN
#undef AT
}

static void test_files(void) {
	char path[600], buf[64];
	/* D113: the apps see the firmware's own root. */
	CHECK_STR(FW89_FOLDER_SYSTEM, FW89_VAR);
	CHECK_STR(FW89_FOLDER_APPS, FW89_VAR_APPS);
	/* One order of the drives for the apps and the firmware. */
	CHECK_INT(FW89_DRIVE_PHONE, 0);
	CHECK_INT(FW89_DRIVE_PHONE, PLATFORM_DRIVE_DATA);
	CHECK_INT(FW89_DRIVE_CACHE, PLATFORM_DRIVE_CACHE);
	CHECK_INT(FW89_DRIVE_CONFIG, PLATFORM_DRIVE_CONFIG);
	CHECK_INT(FW89_DRIVE_APPS, PLATFORM_DRIVE_APPS);
	CHECK_INT(FW89_DRIVE_CARD, PLATFORM_DRIVE_CARD);
	CHECK_INT(FW89_DRIVE_CARD, FW89_DRIVE_COUNT - 1);
	CHECK_INT(FW89_DRIVE_COUNT, PLATFORM_DRIVES);
	CHECK_INT(fw89_app_get_file_path("music", "queue.m3u8", path, sizeof(path)), 0);
	snprintf(buf, sizeof(buf), "%s", path + strlen(apps_dir));
	CHECK_STR(buf, "/music/queue.m3u8");
	struct stat sb;
	CHECK(stat(apps_dir, &sb) == 0 && S_ISDIR(sb.st_mode));
	char longname[FW89_FILE_NAME_MAX_UTF16_UNITS + 1];
	memset(longname, 'n', sizeof(longname) - 1);
	longname[sizeof(longname) - 1] = '\0'; /* exactly the limit */
	CHECK_INT(fw89_app_get_file_path("music", longname, path, sizeof(path)), 0);
	char toolong[sizeof(longname) + 1];
	snprintf(toolong, sizeof(toolong), "%sn", longname);
	CHECK_INT(fw89_app_get_file_path("music", toolong, path, sizeof(path)), -ENAMETOOLONG);
	CHECK_INT(fw89_app_get_file_path("music", "sub/x", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_app_get_file_path("", "x", path, sizeof(path)), -EINVAL);
	CHECK_INT(fw89_app_get_file_path("music", "x", path, 8), -ENAMETOOLONG);

	CHECK_INT(fw89_app_get_file_path("hello", "note", path, sizeof(path)), 0);
	CHECK_INT(fw89_file_replace(path, "first.", 6), 0);
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "first.");

	fw89_file_update *u, *busy;
	CHECK_INT(fw89_file_update_begin(path, &u), 0);
	CHECK_INT(fw89_file_update_begin(path, &busy), -EBUSY);
	CHECK_INT(fw89_file_open_read(path), -EBUSY);
	CHECK(!busy);
	CHECK_INT(fw89_file_replace(path, "busy", 4), -EBUSY);
	CHECK(u != NULL);
	if (u) {
		CHECK_INT(fw89_file_update_write(u, "sec", 3), 0);
		CHECK_INT(fw89_file_update_write(u, "ond.", 4), 0);
		CHECK_INT(fw89_file_update_commit(u), 0);
	}
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "second.");

	CHECK_INT(fw89_file_update_begin(path, &u), 0);
	CHECK(u != NULL);
	if (u) {
		CHECK_INT(fw89_file_update_write(u, "lost", 4), 0);
		fw89_file_update_cancel(u);
	}
	read_file(path, NULL, buf, sizeof(buf));
	CHECK_STR(buf, "second.");

	/* No room even for the new name: nothing is left beside the old file. */
	char left[620];
	rename_fails = true;
	CHECK_INT(fw89_file_replace(path, "new", 3), -ENOSPC);
	rename_fails = false;
	snprintf(left, sizeof(left), "%s.~fw.tmp", path);
	CHECK(access(left, F_OK) < 0);
	snprintf(left, sizeof(left), "%s.~fw", path);
	CHECK(access(left, F_OK) < 0);

	CHECK_INT(fw89_file_read_all(path, buf, 7), 7);
	CHECK(!memcmp(buf, "second.", 7));
	CHECK_INT(fw89_file_read_all(path, buf, 6), -EFBIG);
	CHECK_INT(fw89_file_update_begin(path, &u), 0);
	CHECK_INT(fw89_file_update_write(u, NULL, 1), -EINVAL);
	CHECK_INT(fw89_file_update_commit(u), -EINVAL);
	char ready[620];
	snprintf(ready, sizeof(ready), "%s.~fw", path);
	FILE *staged = fopen(ready, "w");
	CHECK(staged && fputs("ready", staged) >= 0 && fclose(staged) == 0);
	CHECK_INT(fw89_file_read_all(path, buf, sizeof(buf)), 7);
	CHECK(access(ready, F_OK) < 0);
	staged = fopen(ready, "w");
	CHECK(staged && fputs("ready", staged) >= 0 && fclose(staged) == 0);
	CHECK(unlink(path) == 0);
	CHECK_INT(fw89_file_read_all(path, buf, sizeof(buf)), 5);
	CHECK(!memcmp(buf, "ready", 5));
	/* Legacy records need a validator. Only a legacy reader may discard a rejected .tmp. */
	char tmp[620];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	CHECK(unlink(path) == 0);
	FILE *f = fopen(tmp, "w");
	CHECK(f && fputs("third.", f) >= 0 && fclose(f) == 0);
	read_file(path, ends_ok, buf, sizeof(buf));
	CHECK_STR(buf, "third.");
	CHECK(unlink(path) == 0);
	f = fopen(tmp, "w");
	CHECK(f && fputs("cut", f) >= 0 && fclose(f) == 0);
	CHECK_INT(fw89_file_open_legacy(path, ends_ok, NULL), -ENOENT);
	CHECK(access(tmp, F_OK) != 0);
	f = fopen(tmp, "w");
	CHECK(f && fputs("whole.", f) >= 0 && fclose(f) == 0);
	CHECK_INT(fw89_file_open_read(path), -ENOENT);
	CHECK(access(tmp, F_OK) == 0);
	CHECK(unlink(tmp) == 0);
	CHECK_INT(fw89_file_replace(path, NULL, 0), 0);
	CHECK_INT(fw89_file_read_all(path, NULL, 0), 0);

	CHECK_INT(fw89_path_join("/card/Music", "../Podcasts/./a.mp3", buf, sizeof(buf)), 0);
	CHECK_STR(buf, "/card/Podcasts/a.mp3");
	CHECK_STR(fw89_path_file_name("/card/Music/song.mp3"), "song.mp3");
	CHECK_INT(fw89_path_parent_length("/card/Music/song.mp3"), 11);
	CHECK_STR(fw89_path_extension("/card/Music/song.mp3"), "mp3");
	CHECK(fw89_path_is_within("/card/Music", "/card"));
	CHECK(!fw89_path_is_within("/cards", "/card"));
}

/* The line as Bresenham's loop walks it, every step of it. */
static void walk_line(uint16_t *px, int w, int h, int x0, int y0, int x1, int y1) {
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), err = dx + dy;
	for (;;) {
		if (x0 >= 0 && y0 >= 0 && x0 < w && y0 < h)
			px[y0 * w + x0] = 1;
		if (x0 == x1 && y0 == y1)
			return;
		int e2 = 2 * err;
		if (e2 >= dy)
			err += dy, x0 += x0 < x1 ? 1 : -1;
		if (e2 <= dx)
			err += dx, y0 += y0 < y1 ? 1 : -1;
	}
}

static void test_lines(void) {
	enum { W = 7, H = 5 };
	struct fw89_surface *s = fw89_surface_create(W, H);
	CHECK(s != NULL);
	unsigned wrong = 0;
	for (int x0 = -6; x0 < 13; x0 += 2)
		for (int y0 = -7; y0 < 12; y0 += 3)
			for (int x1 = -9; x1 < 16; x1++)
				for (int y1 = -9; y1 < 14; y1++) {
					uint16_t want[W * H] = {0};
					walk_line(want, W, H, x0, y0, x1, y1);
					fw89_surface_fill_rectangle(s, 0, 0, W, H, 0);
					fw89_surface_draw_line(s, x0, y0, x1, y1, 1);
					for (int y = 0; y < H; y++)
						wrong += memcmp(s->pixels + y * s->stride, want + y * W, W * 2) != 0;
				}
	CHECK_INT(wrong, 0);

	/* Ends as far away as they get, over the whole surface at once. */
	fw89_surface_fill_rectangle(s, 0, 0, W, H, 0);
	fw89_surface_draw_line(s, INT_MIN, 2, INT_MAX, 2, 3);
	fw89_surface_draw_line(s, 4, INT_MAX, 4, INT_MIN, 4);
	for (int x = 0; x < W; x++)
		CHECK_INT(s->pixels[2 * s->stride + x], x == 4 ? 4 : 3);
	for (int y = 0; y < H; y++)
		CHECK_INT(s->pixels[y * s->stride + 4], 4);
	fw89_surface_fill_rectangle(s, 0, 0, W, H, 0);
	fw89_surface_draw_line(s, INT_MIN, INT_MIN, INT_MAX, INT_MAX, 5);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			CHECK_INT(s->pixels[y * s->stride + x], x == y ? 5 : 0);
	fw89_surface_draw_line(s, INT_MAX, INT_MIN, INT_MAX, INT_MAX, 6);
	fw89_surface_draw_line(s, INT_MIN, INT_MAX, INT_MIN, INT_MAX, 6);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			CHECK(s->pixels[y * s->stride + x] != 6);
	fw89_surface_destroy(s);
}

static void test_surface(void) {
	CHECK(fw89_surface_create(0, 4) == NULL);
	struct fw89_surface *s = fw89_surface_create(8, 4);
	CHECK(s != NULL);
	if (!s)
		return;
	CHECK_INT(s->pixels[31], 0);
	fw89_surface_fill_rectangle(s, -2, -1, 4, 3, 0x1111);
	CHECK_INT(s->pixels[0], 0x1111);
	CHECK_INT(s->pixels[1 * 8 + 1], 0x1111);
	CHECK_INT(s->pixels[2], 0);
	CHECK_INT(s->pixels[2 * 8], 0);
	fw89_surface_fill_rectangle(s, 6, 3, 10, 10, 0x2222);
	CHECK_INT(s->pixels[3 * 8 + 7], 0x2222);
	CHECK_INT(s->pixels[2 * 8 + 7], 0);

	const uint16_t src[3 * 2] = {1, 2, 3, 4, 5, 6};
	fw89_surface_draw_pixels(s, -1, 2, src, 3, 2, 3);
	CHECK_INT(s->pixels[2 * 8], 2);
	CHECK_INT(s->pixels[2 * 8 + 1], 3);
	CHECK_INT(s->pixels[3 * 8], 5);
	fw89_surface_draw_pixels(s, 7, 0, src, 3, 2, 3);
	CHECK_INT(s->pixels[7], 1);
	CHECK_INT(s->pixels[8 + 7], 4);

	/* Places and sizes whose sums don't fit an int. */
	fw89_surface_fill_rectangle(s, 0, 0, 8, 4, 0);
	fw89_surface_fill_rectangle(s, 6, 3, INT_MAX, INT_MAX, 0x4444);
	CHECK_INT(s->pixels[3 * 8 + 7], 0x4444);
	CHECK_INT(s->pixels[3 * 8 + 5], 0);
	fw89_surface_draw_pixels(s, 7, 3, src, INT_MAX, INT_MAX, 3);
	CHECK_INT(s->pixels[3 * 8 + 7], 1);
	fw89_surface_fill_rectangle(s, INT_MIN, INT_MIN, INT_MAX, INT_MAX, 0x5555);
	fw89_surface_fill_rectangle(s, INT_MAX, 0, INT_MAX, 1, 0x5555);
	fw89_surface_fill_rectangle(s, 0, 0, INT_MIN, 1, 0x5555);
	fw89_surface_draw_pixels(s, INT_MIN, 0, src, 3, 2, 3);
	CHECK_INT(s->pixels[0], 0);
	fw89_surface_fill_rectangle(s, -1, -1, INT_MAX, INT_MAX, 0x6666);
	CHECK_INT(s->pixels[0], 0x6666);
	CHECK_INT(s->pixels[31], 0x6666);

	fw89_surface_fill_rectangle(s, 0, 0, 8, 4, 0);
	fw89_surface_draw_line(s, 0, 0, 7, 3, 0xFFFF);
	CHECK_INT(s->pixels[0], 0xFFFF);
	CHECK_INT(s->pixels[3 * 8 + 7], 0xFFFF);
	unsigned lit = 0;
	for (int i = 0; i < 32; i++)
		lit += s->pixels[i] == 0xFFFF;
	CHECK_INT(lit, 8);
	fw89_surface_draw_line(s, -5, 1, 20, 1, 0x3333); /* clipped, no writes outside */
	CHECK_INT(s->pixels[8], 0x3333);
	CHECK_INT(s->pixels[15], 0x3333);
	CHECK_INT(fw89_color_rgb565(255, 255, 255), 0xFFFF);
	CHECK_INT(fw89_color_rgb565(255, 0, 0), 0xF800);
	fw89_surface_destroy(s);
	fw89_surface_destroy(NULL);
}

static void test_sms_without_service(void) {
	struct fw89_sms sms;
	struct fw89_sms_length count;
	uint32_t id;
	CHECK_INT(fw89_sms_get_length("abc", &count), -ENOSYS);
	CHECK_INT(fw89_sms_get_by_index(0, &sms), -ENOSYS);
	CHECK_INT(fw89_sms_get_text(1, sms.text, sizeof(sms.text)), -ENOSYS);
	CHECK_INT(fw89_sms_submit_parts("123", "abc", 1, 0, &id), -ENOSYS);
	CHECK_INT(fw89_ussd_start("*100#", &id), -ENOSYS);
	CHECK_INT(fw89_ussd_cancel(1), -ENOSYS);
	CHECK_INT(fw89_sms_mark_read(1), -ENOSYS);
	CHECK_INT(fw89_sms_delete(1), -ENOSYS);
	struct fw89_transmit tx;
	CHECK_INT(fw89_telephony_transmit_get(&tx), -ENOSYS);
	CHECK_INT(fw89_telephony_transmit_set(true, NULL), -ENOSYS);
}

static void test_audio(void) {
	struct fw89_playback pb;
	CHECK_INT(fw89_audio_volume(), 9);
	CHECK_INT(fw89_audio_set_volume(FW89_VOLUME_MAX + 1), -ERANGE);
	CHECK_INT(fw89_audio_set_volume(4), 0);
	CHECK_INT(fw89_audio_query_playback(&pb), -ENOSYS);
	CHECK_INT(pb.volume, 4);
	CHECK_INT(fw89_audio_play_file("/card/a.mp3", 0), -ENOSYS);
	CHECK_INT(fw89_audio_set_equalizer(FW89_EQUALIZER_COUNT), -ERANGE);
	CHECK_INT(fw89_sdk_version(), 0x10003);
	CHECK_INT(FW89_SDK_VERSION, (1u << 16) + 3);
	fw89_microphone *cap = NULL;
	CHECK_INT(fw89_microphone_start(FW89_MICROPHONE_RATE_8K, 1000, &cap), -ENOSYS);
	CHECK_INT(fw89_microphone_start(FW89_MICROPHONE_RATE_16K, 1000, &cap), -ENOSYS);
	CHECK_INT(fw89_microphone_start(44100, 1000, &cap), -ENOTSUP);
}

static struct fw89_media_now_playing heard;
void sdk_media_now_heard(const struct mediad_msg *m) {
	heard.song_id = m->u.now.track;
}

/* No mediad and no index: everything is empty or -ENOSYS, nothing crashes. */
static void test_media(const char *dir) {
	struct fw89_media_library_status st;
	struct fw89_media_now_playing now;
	struct fw89_media_song song;
	uint16_t px[4];
	sdk_media_set_dir(dir);
	CHECK_INT(fw89_media_get_library_status(&st), -ENOSYS);
	CHECK_INT(fw89_media_view_count(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE), 0);
	CHECK_INT(fw89_media_view_count(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE), 0);
	CHECK_INT(fw89_media_get_song(0, &song) < 0, 1);
	CHECK_INT(fw89_media_query_now_playing(&now), -ENOSYS);
	CHECK_INT(now.song_id, FW89_MEDIA_NONE);
	CHECK_INT(fw89_media_get_cover(1, FW89_SIZE_COVER_THUMBNAIL, px, 4) < 0, 1);
	CHECK_INT(fw89_media_play_view(FW89_MEDIA_VIEW_COUNT, 0, 0), -EINVAL);
	CHECK_INT(fw89_media_skip_to_next_song(), -ENOSYS);
	CHECK_INT(fw89_media_play_file("/card/a.mp3"), -ENOSYS);
	CHECK_INT(fw89_media_play_file(""), -ENAMETOOLONG);
	CHECK_INT(heard.song_id, 0);
	CHECK_INT(fw89_media_get_song(MEDIAD_FILE | 1, &song), -ENOENT);
	CHECK_STR(fw89_media_format_name(FW89_MEDIA_FORMAT_MP3), "MP3");
}

/* A folder's name is its path's last part also when the path is longer than the group's text. */
static void test_media_folders(const char *dir) {
	static const char *const folders[] = {"/card/Music",
	        "/card/Музыка/Русский рок/Гражданская оборона/1989 - Русское поле экспериментов/Диск 2 - Бонусы"};
	static const char *const names[] = {"Music", "Диск 2 - Бонусы"};
	char path[600];
	snprintf(path, sizeof(path), "%s/library.idx", dir);
	struct mdxb *b = mdxb_new(2);
	CHECK(b != NULL);
	if (!b)
		return;
	for (unsigned i = 0; i < 2; i++) {
		struct mdxb_entry e = {.folder = folders[i], .name = "a.mp3", .title = "", .artist = "",
		        .album_artist = "", .album = "", .genre = ""};
		CHECK_INT(mdxb_add(b, &e), 0);
	}
	CHECK_INT(mdxb_write(b, path, 1, NULL), 0);
	mdxb_free(b);
	sdk_media_set_dir(dir);
	CHECK_INT(fw89_media_view_count(FW89_MEDIA_VIEW_FOLDERS, FW89_MEDIA_NONE), 2);
	for (unsigned i = 0; i < 2; i++) {
		struct fw89_media_group g;
		uint32_t id;
		CHECK_INT(fw89_media_view_get_ids(FW89_MEDIA_VIEW_FOLDERS, FW89_MEDIA_NONE, i, &id, 1), 1);
		CHECK_INT(fw89_media_get_group(FW89_MEDIA_VIEW_FOLDERS, id, &g), 0);
		CHECK_STR(g.name, names[i]);
		CHECK(!strncmp(g.subtitle, folders[i], strlen(g.subtitle)));
	}
	sdk_media_close_index();
}

/* The ids of a folder's files: with the library's entry, and with only a name. */
static void test_media_files(const char *dir) {
	struct mediad_config cfg;
	char music[500], path[600], got[600];
	snprintf(music, sizeof(music), "%s/folder", dir);
	mkdir(music, 0755);
	static const char *const names[] = {"a.mp3", "b.mid"};
	for (unsigned i = 0; i < 2; i++) {
		snprintf(path, sizeof(path), "%s/%s", music, names[i]);
		FILE *f = fopen(path, "w");
		CHECK(f != NULL);
		if (f)
			fclose(f);
	}
	snprintf(path, sizeof(path), "%s/library.idx", dir);
	struct mdxb *b = mdxb_new(1);
	struct mdxb_entry e = {.folder = music, .name = "a.mp3", .title = "Title", .artist = "Artist",
	        .album_artist = "", .album = "Album", .genre = ""};
	CHECK_INT(mdxb_add(b, &e), 0);
	CHECK_INT(mdxb_write(b, path, 1, NULL), 0);
	mdxb_free(b);
	sdk_media_set_dir(dir);
	mediad_config_default(&cfg);
	cfg.cache_dir = dir;
	struct mediad *md = mediad_create(&cfg);
	CHECK(md != NULL);
	snprintf(path, sizeof(path), "%s/b.mid", music);
	CHECK_INT(mediad_play_file(md, path), MEDIAD_EOK);
	while (mediad_step_wait(md) == 0)
		mediad_step(md);
	uint32_t ids[3];
	CHECK_INT(mediad_view_page(md, MEDIAD_V_QUEUE, MDX_NONE, 0, 3, ids), 2);
	struct fw89_media_song song;
	CHECK_INT(fw89_media_get_song(ids[0], &song), 0);
	CHECK_STR(song.title, "Title");
	CHECK_STR(song.album, "Album");
	CHECK(song.id == ids[0] && song.album_id != FW89_MEDIA_NONE);
	CHECK_INT(fw89_media_get_song(ids[1], &song), 0);
	CHECK_STR(song.title, "b");
	CHECK(song.id == ids[1] && song.album_id == FW89_MEDIA_NONE && song.title_from_file_name);
	CHECK_INT(fw89_media_get_song_path(ids[1], got, sizeof(got)), 0);
	CHECK_STR(got, path);
	mediad_destroy(md);
	CHECK_INT(fw89_media_get_song(ids[0], &song), -ENOENT);
	CHECK_INT(fw89_media_get_song_path(ids[0], got, sizeof(got)), -ENOENT);
	sdk_media_close_index();
}

/* Names as Files sorts them: numbers by value, case and accents ignored, then bytes. */
static void test_names(void) {
	CHECK_INT(fw89_name_compare("Track 2.mp3", "Track 10.mp3"), -1);
	CHECK_INT(fw89_name_compare("track 10", "Track 9"), 1);
	CHECK_INT(fw89_name_compare("Ёлка", "ёлка"), -1);
	CHECK_INT(fw89_name_compare("ёлка", "ёлка"), 0);
	CHECK_INT(fw89_name_compare("Björk", "Bjorn"), -1);
	CHECK_INT(fw89_name_compare("Яблоко", "арбуз"), 1);
	CHECK(fw89_name_equals("Music", "MUSIC"));
	CHECK(fw89_name_equals("Подкасты", "ПОДКАСТЫ"));
	CHECK(fw89_name_equals("Björk.mp3", "BJORK.MP3"));
	CHECK(!fw89_name_equals("Music", "Music2"));
	CHECK(!fw89_name_equals("Track 01", "Track 1"));
	CHECK(!fw89_name_equals("", "a"));
	CHECK(fw89_name_equals("", ""));
}

/* Claim the service reference before replying, just as audiod does.
 * The reader can then consume a short sound after the writer has closed. */
static void *accept_pcm(void *arg) {
	struct bus *b = arg;
	struct bus_msg msg;
	struct audiod_msg request = {0};
	if (bus_recv(b, &msg, 5000) != (int)sizeof(request.u.feed) || msg.h.type != AUDIOD_REQ_FEED)
		return NULL;
	memcpy(&request, msg.data, sizeof(request.u.feed));
	struct audiod_feed *feed = audiod_claim_feed(request.u.feed.feed);
	bus_reply(b, &msg, feed ? 0 : -EINVAL, NULL, 0);
	return feed;
}

static void test_pcm(struct bus *b) {
	fw89_audio_stream *stream = NULL;
	int16_t samples[16384] = {-32768, 32767, 0, -1};
	CHECK_INT(fw89_audio_stream_open(0, 1, &stream), -EINVAL);
	CHECK_INT(fw89_audio_stream_open(8000, 3, &stream), -EINVAL);
	CHECK_INT(fw89_audio_stream_open(8000, 1, &stream), 0);
	if (!stream)
		return;
	size_t room = fw89_audio_stream_writable_frames(stream);
	CHECK_INT(fw89_audio_stream_write(stream, NULL, 1), -EINVAL);
	CHECK_INT(fw89_audio_stream_write(stream, samples, 4), 4);
	CHECK_INT(fw89_audio_stream_writable_frames(stream), room - 4);
	CHECK_INT(fw89_audio_stream_queued_frames(stream), 0);
	pthread_t thread;
	CHECK_INT(pthread_create(&thread, NULL, accept_pcm, b), 0);
	CHECK_INT(fw89_audio_stream_finish(stream), 0);
	void *feed = NULL;
	CHECK_INT(pthread_join(thread, &feed), 0);
	CHECK(feed != NULL);
	if (feed) {
		struct dec_reader reader;
		uint8_t header[44], expected[44];
		int16_t received[4];
		audiod_feed_reader(feed, &reader);
		audiod_feed_pcm_header(expected, 8000, 1);
		CHECK_INT(reader.read(reader.ctx, header, sizeof(header)), sizeof(header));
		CHECK_INT(memcmp(header, expected, sizeof(header)), 0);
		CHECK_INT(reader.read(reader.ctx, received, sizeof(received)), sizeof(received));
		CHECK_INT(memcmp(received, samples, sizeof(received)), 0);
		CHECK_INT(reader.read(reader.ctx, received, sizeof(received)), 0);
		audiod_feed_unref(feed);
	}

	CHECK_INT(fw89_audio_stream_open(44100, 2, &stream), 0);
	if (!stream)
		return;
	room = fw89_audio_stream_writable_frames(stream);
	CHECK(room > 0 && room <= 8192);
	CHECK_INT(pthread_create(&thread, NULL, accept_pcm, b), 0);
	CHECK_INT(fw89_audio_stream_write(stream, samples, 8192), room);
	CHECK_INT(pthread_join(thread, &feed), 0);
	CHECK_INT(fw89_audio_stream_writable_frames(stream), 0);
	CHECK_INT(fw89_audio_stream_write(stream, samples, 1), 0);
	CHECK(feed != NULL);
	if (feed) {
		struct dec_reader reader;
		uint8_t bytes[44];
		audiod_feed_reader(feed, &reader);
		CHECK_INT(fw89_audio_stream_queued_frames(stream), room);
		CHECK_INT(reader.read(reader.ctx, bytes, 4), 4);
		CHECK_INT(fw89_audio_stream_queued_frames(stream), room);
		CHECK_INT(reader.read(reader.ctx, bytes, 44), 44);
		CHECK_INT(fw89_audio_stream_queued_frames(stream), room - 1);
		CHECK_INT(fw89_audio_stream_write(stream, samples, 12), 12);
		CHECK_INT(fw89_audio_stream_writable_frames(stream), 0);
		audiod_feed_abort(feed);
		CHECK_INT(fw89_audio_stream_writable_frames(stream), 0);
		CHECK_INT(fw89_audio_stream_write(stream, NULL, 0), -EPIPE);
		CHECK_INT(fw89_audio_stream_write(stream, samples, 1), -EPIPE);
		CHECK_INT(fw89_audio_stream_queued_frames(stream), 0);
	}
	CHECK_INT(fw89_audio_stream_close(stream), 0);
	if (feed)
		audiod_feed_unref(feed);
}

/* A beep goes to audiod without waiting for an answer: here audiod never gives one. */
static void test_beep(void) {
	fw89_audio_stream *stream = NULL;
	CHECK_INT(fw89_audio_stream_open(44100, 2, &stream), -ENOSYS);
	CHECK_INT(fw89_audio_play_tone(440, 100, 4), -ENOSYS);
	char prefix[24];
	struct bus_msg msg;
	struct timespec t0, t1;
	snprintf(prefix, sizeof(prefix), "/fw89t%ld.", (long)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	struct bus *ui = bus_open(BUS_EP_UI, 0), *audiod = bus_open(BUS_EP_AUDIOD, 0);
	CHECK(ui && audiod);
	if (!ui || !audiod)
		return;
	sdk_port_init(ui);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	CHECK_INT(fw89_audio_play_system_sound(FW89_SYSTEM_SOUND_WARNING), 0);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 500);
	CHECK_INT(fw89_audio_play_system_sound(FW89_SYSTEM_SOUND_WARNING + 1), -ERANGE);
	CHECK_INT(bus_recv(audiod, &msg, 0), (int)sizeof(uint32_t));
	CHECK_INT(msg.h.type, AUDIOD_REQ_BEEP);
	CHECK_INT(msg.h.kind, BUS_K_SEND);
	CHECK_INT(bus_recv(audiod, &msg, 0), -EAGAIN);
	CHECK_INT(fw89_audio_play_tone(16384, 100, 4), -ERANGE);
	CHECK_INT(fw89_audio_play_tone(440, 100, 4), 0);
	CHECK_INT(bus_recv(audiod, &msg, 0), (int)sizeof(uint32_t));
	CHECK_INT(msg.h.type, AUDIOD_REQ_TONE);
	uint32_t tone;
	memcpy(&tone, msg.data, sizeof(tone));
	CHECK_INT(AUDIOD_TONE_FREQ(tone), 440);
	CHECK_INT(AUDIOD_TONE_MS(tone), 100);
	CHECK_INT(AUDIOD_TONE_LEVEL(tone), 4);
	test_pcm(audiod);
	sdk_port_init(NULL);
	bus_close(audiod);
	bus_close(ui);
}

/* audiod for test_audio_error: answers each status call with the next of TRACKS. */
struct status_server {
	struct bus *bus;
	const uint32_t *tracks;
	unsigned n;
};

static void *serve_status(void *arg) {
	struct status_server *s = arg;
	for (unsigned i = 0; i < s->n; i++) {
		struct bus_msg msg;
		struct audiod_status st = {.track = s->tracks[i]};
		if (bus_recv(s->bus, &msg, 5000) < 0)
			break;
		CHECK_INT(msg.h.type, AUDIOD_REQ_STATUS);
		CHECK_INT(bus_reply(s->bus, &msg, 0, &st, sizeof(st)), 0);
	}
	return NULL;
}

/* The state has the last error until a later track opens: also a failed open's, which leaves
 * audiod at the track before or at none (0). A stop of the later one doesn't bring it back. */
static void test_audio_error(void) {
	static const uint32_t tracks[] = {5, 5, 6, 0, 7, 0};
	static const int32_t errors[] = {0, -ENOENT, -ENOENT, -ENOENT, 0, 0};
	struct fw89_playback pb;
	struct bus *ui = bus_open(BUS_EP_UI, 0), *audiod = bus_open(BUS_EP_AUDIOD, 0);
	CHECK(ui && audiod);
	if (!ui || !audiod)
		return;
	struct status_server s = {.bus = audiod, .tracks = tracks, .n = 6};
	pthread_t thread;
	CHECK_INT(pthread_create(&thread, NULL, serve_status, &s), 0);
	sdk_port_init(ui);
	for (unsigned i = 0; i < 6; i++) {
		CHECK_INT(fw89_audio_query_playback(&pb), 0);
		CHECK_INT(pb.track_id, tracks[i]);
		CHECK_INT(pb.error, errors[i]);
		if (i == 0)
			sdk_audio_error_heard(6, -ENOENT);
	}
	pthread_join(thread, NULL);
	/* A later track that only an event told of. */
	sdk_audio_error_heard(8, -EIO);
	sdk_audio_from_status(&(struct audiod_status){.track = 9}, &pb);
	CHECK_INT(sdk_audio_error_at(0), 0);
	/* Another client's sound (a MIDlet's) while the queue is stopped is not the player's. */
	pb.state = FW89_PLAYBACK_PLAYING;
	CHECK_INT(sdk_audio_player_state(&pb, FW89_PLAYBACK_PLAYING), FW89_PLAYBACK_PLAYING);
	CHECK_INT(sdk_audio_player_state(&pb, FW89_PLAYBACK_STOPPED), FW89_PLAYBACK_STOPPED);
	sdk_port_init(NULL);
	bus_close(audiod);
	bus_close(ui);
}

/* The sanitizers' own (their header isn't always installed). */
int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
        void (*free_hook)(const volatile void *));

static size_t largest_alloc;

static void saw_malloc(const volatile void *p, size_t n) {
	(void)p;
	if (n > largest_alloc)
		largest_alloc = n;
}

static void saw_free(const volatile void *p) {
	(void)p;
}

/* Bits as deflate has them: a Huffman code's highest first. */
static void code(uint8_t *out, size_t *at, unsigned bits, unsigned n) {
	while (n--) {
		out[*at / 8] |= (uint8_t)((bits >> n & 1) << (*at % 8));
		++*at;
	}
}

static void test_inflate(void) {
	/* One zero, then 258 more of it 8000 times: 2 MB. */
	static uint8_t bomb[16384], hello[] = {0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00};
	size_t at = 0;
	code(bomb, &at, 6, 3); /* the last block, fixed codes */
	code(bomb, &at, 0x30, 8);
	for (unsigned i = 0; i < 8000; i++)
		code(bomb, &at, 0xc5 << 5, 13);
	code(bomb, &at, 0, 7);
	size_t len = at / 8 + 1, full = 1 + 8000 * 258;

	char out[8] = {0};
	CHECK_INT(fw89_inflate(out, sizeof(out), hello, sizeof(hello)), 5);
	CHECK(!memcmp(out, "hello", 5));
	CHECK_INT(fw89_inflate(out, 5, hello, sizeof(hello)), 5);
	CHECK_INT(fw89_archive_inflate(hello, sizeof(hello), out, 4), -ENOSPC);
	CHECK_INT(fw89_inflate(out, 5, hello, sizeof(hello) - 2), -EINVAL);
	CHECK_INT(fw89_archive_inflate(hello, sizeof(hello), out, 0), -ENOSPC);

	uint8_t *big = malloc(full);
	CHECK(big != NULL);
	/* Neither a second buffer of the output's size nor, without a limit, all of it. */
	__sanitizer_install_malloc_and_free_hooks(saw_malloc, saw_free);
	largest_alloc = 0;
	CHECK_INT(fw89_inflate(big, full, bomb, len), (long)full);
	CHECK_INT(fw89_archive_inflate(bomb, len, big, 0), -ENOSPC);
	CHECK(largest_alloc < 65536);
	free(big);
	CHECK_INT(fw89_inflate(NULL, 0, (const uint8_t[]){3, 0}, 2), 0);
}

int main(int argc, char *argv[]) {
	if (argc != 2) {
		fprintf(stderr, "usage: test_sdk WORKDIR\n");
		return 2;
	}
	fw89_instruction_cache_sync(NULL, 0);
	uint32_t code = 0;
	fw89_instruction_cache_sync(&code, sizeof(code));
	rm_tree(argv[1]);
	mkdir(argv[1], 0755);
	snprintf(settings_dir, sizeof(settings_dir), "%s/settings", argv[1]);
	snprintf(apps_dir, sizeof(apps_dir), "%s/apps", argv[1]);
	sdk_port_set_dirs(settings_dir, apps_dir);
	sdk_port_init(NULL);
	test_settings();
	test_files();
	test_app_folders();
	test_surface();
	test_lines();
	test_audio();
	test_sms_without_service();
	test_media(argv[1]);
	test_media_folders(argv[1]);
	test_media_files(argv[1]);
	test_names();
	test_beep();
	test_audio_error();
	test_inflate();
	return check_result("test_sdk");
}
