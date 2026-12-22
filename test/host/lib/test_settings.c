/* SPDX-License-Identifier: MIT */
/*
 * lib/settings: defaults, types and errors, persistence across "reboots" (fresh processes on the
 * same directory), atomicity (a process that dies between writing and renaming, or is killed at
 * random), damaged files, migration, change notifications, shared handles and threads.
 *
 * Power cuts and failing calls come from cut.h: a cut at every step of a save, and of the open
 * after it, must leave the old values or the new ones, never the defaults when a file existed.
 * Usage: test_settings WORKDIR (it runs itself as the child processes).
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "cut.h"
#include "settings/settings.h"

enum {
	K_VOLUME = 1,
	K_MUTED = 2,
	K_NAME = 3,
	K_EQ = 4,
	K_COUNTER = 5,
	K_VOLUME_PCT = 6
};

static const uint8_t eq_default[5] = {0, 1, 2, 3, 4};

static const struct settings_key keys_v1[] = {
        SETTINGS_KEY_INT(K_VOLUME, "volume", 5, 0, 10),
        SETTINGS_KEY_BOOL(K_MUTED, "muted", false),
        SETTINGS_KEY_STR(K_NAME, "name", "Phone", 16),
        SETTINGS_KEY_BLOB(K_EQ, "eq", eq_default, sizeof(eq_default), 8),
        SETTINGS_KEY_INT(K_COUNTER, "counter", 0, 0, INT32_MAX),
};
static const struct settings_ns ns_v1 = {"test", SETTINGS_NS_TEST, 1, keys_v1, 5, NULL};
/* The same keys, written by a newer firmware. */
static const struct settings_ns ns_v3 = {"test", SETTINGS_NS_TEST, 3, keys_v1, 5, NULL};

/* Version 2: volume 0-10 became a percentage; the name's default changed. */
static const struct settings_key keys_v2[] = {
        SETTINGS_KEY_INT(K_VOLUME_PCT, "volume_pct", 50, 0, 100),
        SETTINGS_KEY_BOOL(K_MUTED, "muted", false),
        SETTINGS_KEY_STR(K_NAME, "name", "FW89", 16),
};

static int migrations;

static int migrate_v1(struct settings *s, uint16_t from, const struct settings_old *old) {
	int32_t v;
	migrations++;
	if (from == 1 && settings_old_int(old, K_VOLUME, &v))
		return settings_set_int(s, K_VOLUME_PCT, v * 10);
	return 0;
}

static int migrate_fail(struct settings *s, uint16_t from, const struct settings_old *old) {
	(void)s;
	(void)from;
	(void)old;
	return -1;
}

static const struct settings_ns ns_v2 = {"test", SETTINGS_NS_TEST, 2, keys_v2, 3, migrate_v1};
static const struct settings_ns ns_v2_fail = {
        "test", SETTINGS_NS_TEST, 2, keys_v2, 3, migrate_fail};

/* Same file name, other types and ranges: its records must not leak into ns_v1. */
static const struct settings_key keys_alt[] = {
        SETTINGS_KEY_STR(K_VOLUME, "volume", "", 8),
        SETTINGS_KEY_INT(K_MUTED, "muted", 0, 0, 10),
        SETTINGS_KEY_INT(K_COUNTER, "counter", 0, -100, 100),
        SETTINGS_KEY_BLOB(K_EQ, "eq", NULL, 0, 64),
};
static const struct settings_ns ns_alt = {"test", SETTINGS_NS_TEST, 1, keys_alt, 4, NULL};

static char work[200], self[4096];

/* The result is overwritten by the fourth call after it: copy what must last. */
static const char *wdir(const char *name) {
	static char buf[4][300];
	static int k;
	k = (k + 1) % 4;
	snprintf(buf[k], sizeof(buf[k]), "%s/%s", work, name);
	return buf[k];
}

static void fresh_dir(const char *dir) {
	char cmd[400];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	CHECK_INT(system(cmd), 0);
}

static bool exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0;
}

static long file_size(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/* Child processes */

static int child(int argc, char **argv) {
	const char *cmd = argv[2], *dir = argv[3];
	struct settings *s = settings_open(&ns_v1, dir, NULL);

	if (!s)
		return 2;
	if (!strcmp(cmd, "set") && argc == 6) {
		int r = settings_set_int(s, (uint16_t)atoi(argv[4]), atoi(argv[5]));
		settings_close(s);
		return r == 0 ? 0 : 3;
	}
	if (!strcmp(cmd, "setstr") && argc == 6) {
		int r = settings_set_str(s, (uint16_t)atoi(argv[4]), argv[5]);
		settings_close(s);
		return r == 0 ? 0 : 3;
	}
	if (!strcmp(cmd, "check") && argc == 6) {
		int32_t v = settings_get_int(s, (uint16_t)atoi(argv[4]));
		settings_close(s);
		return v == atoi(argv[5]) ? 0 : 1;
	}
	if (!strcmp(cmd, "checkstr") && argc == 6) {
		char buf[32];
		settings_get_str(s, (uint16_t)atoi(argv[4]), buf, sizeof(buf));
		settings_close(s);
		return strcmp(buf, argv[5]) == 0 ? 0 : 1;
	}
	if (!strcmp(cmd, "loop")) {
		for (;;)
			settings_set_int(s, K_COUNTER, settings_get_int(s, K_COUNTER) + 1);
	}
	return 2;
}

static pid_t spawn(const char *const args[]) {
	pid_t pid = fork();
	if (pid == 0) {
		execv(self, (char *const *)args);
		_exit(127);
	}
	return pid;
}

static int wait_exit(pid_t pid) {
	int status;
	if (waitpid(pid, &status, 0) < 0)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int run(const char *cmd, const char *dir, const char *a, const char *b) {
	const char *args[] = {self, "child", cmd, dir, a, b, NULL};
	return wait_exit(spawn(args));
}

/* Tests */

static void test_tables(void) {
	static const struct settings_key dup[] = {
	        SETTINGS_KEY_INT(1, "a", 0, 0, 1),
	        SETTINGS_KEY_BOOL(1, "b", false),
	};
	static const struct settings_key range[] = {SETTINGS_KEY_INT(1, "a", 5, 0, 4)};
	static const struct settings_key str[] = {SETTINGS_KEY_STR(1, "a", "too long", 8)};
	static const struct settings_key cap[] = {SETTINGS_KEY_STR(1, "a", "", 257)};
	static const struct settings_key bad_utf8[] = {SETTINGS_KEY_STR(1, "a", "\xC3", 8)};
	static const struct settings_key blob[] = {SETTINGS_KEY_BLOB(1, "a", NULL, 4, 8)};
	static const struct settings_key all[] = {SETTINGS_KEY_INT(SETTINGS_KEY_ALL, "a", 0, 0, 1)};
	static const struct settings_key type[] = {{.id = 1, .type = 9, .name = "a"}};
	static const struct settings_key boolean[] = {SETTINGS_KEY_INT(1, "a", 0, 0, 1)};
	struct settings_key b2 = boolean[0];
	b2.type = SETTINGS_BOOL;
	b2.max = 2;
	const struct settings_key *tables[] = {dup, range, str, cap, bad_utf8, blob, all, type, &b2};
	size_t sizes[] = {2, 1, 1, 1, 1, 1, 1, 1, 1};

	for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++) {
		struct settings_ns ns = {"bad", SETTINGS_NS_TEST, 1, tables[i], sizes[i], NULL};
		errno = 0;
		struct settings *s = settings_open(&ns, wdir("tables"), NULL);
		if (s || errno != EINVAL) {
			fprintf(stderr, "table %zu was accepted\n", i);
			failures++;
			settings_close(s);
		}
	}
	struct settings_ns names[] = {{"", 1, 1, boolean, 1, NULL}, {"a/b", 1, 1, boolean, 1, NULL},
	        {"..", 1, 1, boolean, 1, NULL}, {NULL, 1, 1, boolean, 1, NULL},
	        {"ok", 1, 1, NULL, 1, NULL}};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		CHECK(settings_open(&names[i], wdir("tables"), NULL) == NULL && errno == EINVAL);
	CHECK(settings_open(NULL, wdir("tables"), NULL) == NULL && errno == EINVAL);
	char longdir[200];
	memset(longdir, 'x', sizeof(longdir) - 1);
	longdir[0] = '/';
	longdir[sizeof(longdir) - 1] = '\0';
	CHECK(settings_open(&ns_v1, longdir, NULL) == NULL && errno == ENAMETOOLONG);
}

static void test_values(void) {
	char dir[300];
	strcpy(dir, wdir("values"));
	char buf[32];
	uint8_t blob[16];
	struct settings_info info;

	fresh_dir(dir);
	struct settings *s = settings_open(&ns_v1, dir, NULL);
	CHECK(s != NULL);
	settings_get_info(s, &info);
	CHECK(!info.from_file && !info.damaged && !info.migrated && info.file_version == 0);
	CHECK_INT(settings_get_int(s, K_VOLUME), 5);
	CHECK(!settings_get_bool(s, K_MUTED));
	CHECK_INT(settings_get_str(s, K_NAME, buf, sizeof(buf)), 5);
	CHECK_STR(buf, "Phone");
	CHECK_INT(settings_get_blob(s, K_EQ, blob, sizeof(blob)), 5);
	CHECK(memcmp(blob, eq_default, 5) == 0);
	CHECK(!exists(wdir("values/test"))); /* nothing written for defaults */

	CHECK_INT(settings_set_int(s, K_VOLUME, 7), 0);
	CHECK_INT(settings_set_bool(s, K_MUTED, true), 0);
	CHECK_INT(settings_set_str(s, K_NAME, "\xD0\x9C\xD0\xBE\xD0\xB9"), 0); /* Мой */
	CHECK_INT(settings_set_blob(s, K_EQ, "\x09\x08\x07", 3), 0);
	CHECK_INT(settings_get_int(s, K_VOLUME), 7);
	CHECK(settings_get_bool(s, K_MUTED));
	CHECK_INT(settings_get_str(s, K_NAME, buf, sizeof(buf)), 6);
	CHECK_STR(buf, "\xD0\x9C\xD0\xBE\xD0\xB9");
	CHECK_INT(settings_get_str(s, K_NAME, buf, 4), 2); /* cut on a code point */
	CHECK_STR(buf, "\xD0\x9C");
	CHECK_INT(settings_get_blob(s, K_EQ, blob, 2), 3);
	CHECK_INT(settings_get_blob(s, K_EQ, blob, sizeof(blob)), 3);
	CHECK(memcmp(blob, "\x09\x08\x07", 3) == 0);
	CHECK(exists(wdir("values/test")));
	CHECK(!exists(wdir("values/test.tmp")));

	/* errors leave the value alone */
	CHECK_INT(settings_set_int(s, 99, 1), -ENOENT);
	CHECK_INT(settings_set_bool(s, K_VOLUME, true), -EINVAL);
	CHECK_INT(settings_set_str(s, K_VOLUME, "x"), -EINVAL);
	CHECK_INT(settings_set_int(s, K_VOLUME, 11), -ERANGE);
	CHECK_INT(settings_set_int(s, K_VOLUME, -1), -ERANGE);
	CHECK_INT(settings_set_str(s, K_NAME, "0123456789abcdef"), -E2BIG);
	CHECK_INT(settings_set_str(s, K_NAME, "bad\xC3"), -EILSEQ);
	CHECK_INT(settings_set_blob(s, K_EQ, "123456789", 9), -E2BIG);
	CHECK_INT(settings_set_blob(s, 99, "1", 1), -ENOENT);
	CHECK_INT(settings_get_int(s, K_VOLUME), 7);
	CHECK_INT(settings_set_str(s, K_NAME, "0123456789abcde"), 0);
	CHECK_INT(settings_set_blob(s, K_EQ, NULL, 0), 0);
	CHECK_INT(settings_get_blob(s, K_EQ, blob, sizeof(blob)), 0);

	/* wrong getters */
	CHECK_INT(settings_get_int(s, K_MUTED), 0);
	CHECK(!settings_get_bool(s, 99));
	strcpy(buf, "junk");
	CHECK_INT(settings_get_str(s, K_VOLUME, buf, sizeof(buf)), 0);
	CHECK_STR(buf, "");
	CHECK_INT(settings_get_blob(s, K_NAME, blob, sizeof(blob)), 0);

	/* A failed save keeps the old value in memory and on disk. */
	cut_arm(1, CUT_FAIL);
	CHECK_INT(settings_set_int(s, K_VOLUME, 3), -EIO);
	cut_arm(0, CUT_STOP);
	CHECK_INT(settings_get_int(s, K_VOLUME), 7);
	CHECK(!exists(wdir("values/test.tmp")));

	/* On a read-only /data the new value holds for the session; the file keeps the old one. */
	long saved = file_size(wdir("values/test"));
	cut_arm(1, CUT_FAIL_ROFS);
	CHECK_INT(settings_set_int(s, K_VOLUME, 3), 0);
	cut_arm(0, CUT_STOP);
	CHECK_INT(settings_get_int(s, K_VOLUME), 3);
	CHECK_INT(file_size(wdir("values/test")), saved);
	CHECK_INT(settings_set_int(s, K_VOLUME, 7), 0);

	/* Values equal to their defaults are not stored. */
	CHECK_INT(settings_set_int(s, K_VOLUME, 5), 0);
	CHECK_INT(settings_set_bool(s, K_MUTED, false), 0);
	CHECK_INT(settings_set_str(s, K_NAME, "Phone"), 0);
	CHECK_INT(settings_set_blob(s, K_EQ, eq_default, sizeof(eq_default)), 0);
	CHECK_INT(file_size(wdir("values/test")), 16);

	CHECK_INT(settings_set_int(s, K_VOLUME, 9), 0);
	FILE *stale = fopen(wdir("values/test.tmp"), "w");
	fclose(stale);
	CHECK_INT(settings_reset(s), 0);
	CHECK(!exists(wdir("values/test")));
	CHECK(!exists(wdir("values/test.tmp")));
	CHECK_INT(settings_get_int(s, K_VOLUME), 5);
	CHECK_INT(settings_reset(s), 0);
	settings_close(s);
	settings_close(NULL);
}

static void test_reboot(void) {
	char dir[300];
	strcpy(dir, wdir("reboot"));

	fresh_dir(dir);
	CHECK_INT(run("check", dir, "1", "5"), 0);
	CHECK_INT(run("set", dir, "1", "8"), 0);
	CHECK_INT(run("setstr", dir, "3", "\xC3\x89t\xC3\xA9"), 0);
	CHECK_INT(run("check", dir, "1", "8"), 0);
	CHECK_INT(run("checkstr", dir, "3", "\xC3\x89t\xC3\xA9"), 0);
	CHECK_INT(run("check", dir, "1", "6"), 1);
	CHECK_INT(run("set", dir, "5", "123456"), 0);
	CHECK_INT(run("check", dir, "5", "123456"), 0);
	CHECK_INT(run("check", dir, "1", "8"), 0);

	struct settings *s = settings_open(&ns_v1, dir, NULL);
	struct settings_info info;
	settings_get_info(s, &info);
	CHECK(info.from_file && !info.damaged && info.file_version == 1);
	CHECK_INT(settings_get_int(s, K_COUNTER), 123456);
	settings_close(s);
}

static char cut_dir[300];

static int cut_set(void *ctx) {
	struct settings *s = settings_open(&ns_v1, cut_dir, NULL);
	(void)ctx;
	if (!s)
		return 2;
	int r = settings_set_int(s, K_VOLUME, 9);
	settings_close(s);
	return r == 0 ? 0 : 1;
}

static int cut_open(void *ctx) {
	struct settings *s = settings_open(&ns_v1, cut_dir, NULL);
	(void)ctx;
	settings_close(s);
	return s ? 0 : 2;
}

/* The volume a fresh open finds; *from_file and *damaged from its info. No .tmp may be left. */
static int32_t volume_now(bool *from_file, bool *damaged) {
	struct settings *s = settings_open(&ns_v1, cut_dir, NULL);
	struct settings_info info;

	settings_get_info(s, &info);
	int32_t v = settings_get_int(s, K_VOLUME);
	settings_close(s);
	*from_file = info.from_file;
	*damaged = info.damaged;
	CHECK(!exists(wdir("crash/test.tmp")));
	return v;
}

/* Saves volume 9 over volume 3 (or over no file) with a cut or a failure at every step. */
static void test_cuts(void) {
	static const enum cut_mode modes[] = {CUT_STOP, CUT_HALF, CUT_FAIL};
	unsigned runs = 0, from_tmp = 0;
	bool ff, dmg;

	strcpy(cut_dir, wdir("crash"));
	for (int had_file = 0; had_file < 2; had_file++) {
		int32_t old = had_file ? 3 : 5;
		for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
			for (unsigned n = 1;; n++) {
				int ret = -1;
				fresh_dir(cut_dir);
				if (had_file)
					CHECK_INT(run("set", cut_dir, "1", "3"), 0);
				enum cut_result r = cut_run(n, modes[m], cut_set, NULL, &ret);
				CHECK(r != CUT_ERROR);
				bool only_tmp = !exists(wdir("crash/test")) && exists(wdir("crash/test.tmp"));
				int32_t v = volume_now(&ff, &dmg);
				if (r == CUT_NOT_REACHED) {
					CHECK_INT(ret, 0);
					CHECK_INT(v, 9);
					break;
				}
				runs++;
				if (v != old && v != 9)
					fprintf(stderr, "file %d mode %zu step %u: volume %d\n", had_file, m, n,
					        (int)v);
				CHECK(v == old || v == 9);
				CHECK(!dmg);
				CHECK(ff == (had_file || v == 9)); /* never the defaults when a file existed */
				if (r == CUT_FAILED && ret == 0)
					CHECK_INT(v, 9);
				if (r == CUT_FAILED && ret != 0)
					CHECK_INT(v, old);
				if (only_tmp && v == 9)
					from_tmp++;
			}
		}
	}

	/* The step of the save of 9 between NuttX's unlink of the file and its rename. */
	unsigned gap = 0;
	for (unsigned k = 1; k < 50 && !gap; k++) {
		fresh_dir(cut_dir);
		CHECK_INT(run("set", cut_dir, "1", "3"), 0);
		if (cut_run(k, CUT_STOP, cut_set, NULL, NULL) == CUT_CUT && !exists(wdir("crash/test")))
			gap = k;
	}
	CHECK(gap > 0);
	/* A cut at every step of the open that recovers the .tmp: the next open still finds 9. */
	for (unsigned n = 1; gap; n++) {
		fresh_dir(cut_dir);
		CHECK_INT(run("set", cut_dir, "1", "3"), 0);
		cut_run(gap, CUT_STOP, cut_set, NULL, NULL);
		CHECK(!exists(wdir("crash/test")) && exists(wdir("crash/test.tmp")));
		enum cut_result r = cut_run(n, CUT_STOP, cut_open, NULL, NULL);
		CHECK(r == CUT_CUT || r == CUT_NOT_REACHED);
		CHECK_INT(volume_now(&ff, &dmg), 9);
		CHECK(ff && !dmg);
		if (r != CUT_CUT)
			break;
	}
	printf("RESULT settings cut_runs=%u new_from_tmp=%u\n", runs, from_tmp);
	CHECK(runs > 10);
	CHECK(from_tmp > 0);
}

static void test_crashes(void) {
	char dir[300];
	strcpy(dir, wdir("crash"));

	/* Killed at random points of a write loop: always a whole file, never going back. */
	fresh_dir(dir);
	srand(89);
	int32_t last = 0;
	int damaged = 0, kills = 0;
	for (int i = 0; i < 30; i++) {
		const char *args[] = {self, "child", "loop", dir, NULL};
		pid_t pid = spawn(args);
		struct timespec ts = {0, (long)(10 + rand() % 60) * 1000000L};
		nanosleep(&ts, NULL);
		kill(pid, SIGKILL);
		if (wait_exit(pid) == 128 + SIGKILL)
			kills++;
		struct settings *s = settings_open(&ns_v1, dir, NULL);
		struct settings_info info;
		settings_get_info(s, &info);
		damaged += info.damaged;
		int32_t v = settings_get_int(s, K_COUNTER);
		CHECK(v >= last);
		last = v;
		settings_close(s);
		CHECK(!exists(wdir("crash/test.tmp")));
	}
	CHECK_INT(damaged, 0);
	CHECK_INT(kills, 30);
	CHECK(last > 0);
	printf("RESULT kill_runs=%d damaged=%d final_counter=%d\n", kills, damaged, (int)last);
}

static void write_bytes(const char *path, const void *data, size_t n) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && write(fd, data, n) == (ssize_t)n);
	close(fd);
}

static void read_bytes(const char *path, uint8_t *buf, size_t *n) {
	int fd = open(path, O_RDONLY);
	ssize_t r = read(fd, buf, *n);
	*n = r > 0 ? (size_t)r : 0;
	close(fd);
}

static void test_damage(void) {
	char dir[300], file[300];
	strcpy(dir, wdir("damage"));
	strcpy(file, wdir("damage/test"));
	struct settings_info info;
	uint8_t good[512], bad[512];
	size_t n = sizeof(good);

	fresh_dir(dir);
	struct settings *s = settings_open(&ns_v1, dir, NULL);
	settings_set_int(s, K_VOLUME, 2);
	settings_set_str(s, K_NAME, "Mine");
	settings_close(s);
	read_bytes(file, good, &n);
	CHECK(n > 16);

	/* every truncation, and a flipped bit anywhere, gives the defaults */
	for (size_t cut = 0; cut < n; cut += (cut < 20 ? 1 : 7)) {
		write_bytes(file, good, cut);
		s = settings_open(&ns_v1, dir, NULL);
		settings_get_info(s, &info);
		CHECK(info.damaged && !info.from_file);
		CHECK_INT(settings_get_int(s, K_VOLUME), 5);
		settings_close(s);
	}
	for (size_t bit = 0; bit < n * 8; bit += 5) {
		memcpy(bad, good, n);
		bad[bit / 8] ^= (uint8_t)(1u << (bit % 8));
		write_bytes(file, bad, n);
		s = settings_open(&ns_v1, dir, NULL);
		settings_get_info(s, &info);
		CHECK(info.damaged);
		settings_close(s);
	}
	/* trailing garbage */
	memcpy(bad, good, n);
	write_bytes(file, bad, n + 3);
	s = settings_open(&ns_v1, dir, NULL);
	settings_get_info(s, &info);
	CHECK(info.damaged);
	/* the next change writes a good file again */
	CHECK_INT(settings_set_int(s, K_VOLUME, 4), 0);
	settings_close(s);
	s = settings_open(&ns_v1, dir, NULL);
	settings_get_info(s, &info);
	CHECK(!info.damaged && info.from_file);
	CHECK_INT(settings_get_int(s, K_VOLUME), 4);
	settings_close(s);

	/* records of the wrong type or out of range are ignored */
	fresh_dir(dir);
	s = settings_open(&ns_alt, dir, NULL);
	CHECK_INT(settings_set_str(s, K_VOLUME, "loud"), 0);
	CHECK_INT(settings_set_int(s, K_MUTED, 7), 0);
	CHECK_INT(settings_set_int(s, K_COUNTER, -5), 0);
	uint8_t big[20] = {1};
	CHECK_INT(settings_set_blob(s, K_EQ, big, sizeof(big)), 0);
	settings_close(s);
	s = settings_open(&ns_v1, dir, NULL);
	settings_get_info(s, &info);
	CHECK(info.from_file && !info.damaged);
	CHECK_INT(settings_get_int(s, K_VOLUME), 5);
	CHECK(!settings_get_bool(s, K_MUTED));
	CHECK_INT(settings_get_int(s, K_COUNTER), 0);
	CHECK_INT(settings_get_blob(s, K_EQ, big, sizeof(big)), 5);
	settings_close(s);

	/* a file too big to be a settings file */
	static uint8_t huge[70000];
	write_bytes(file, huge, sizeof(huge));
	s = settings_open(&ns_v1, dir, NULL);
	settings_get_info(s, &info);
	CHECK(info.damaged);
	settings_close(s);
}

/* The next reads fail, as on an I/O error. */
static bool fail_read;
ssize_t __real_read(int fd, void *buf, size_t n);
ssize_t __wrap_read(int fd, void *buf, size_t n);
ssize_t __wrap_read(int fd, void *buf, size_t n) {
	if (!fail_read)
		return __real_read(fd, buf, n);
	errno = EIO;
	return -1;
}

/* A good file that can't be read once is not replaced by the defaults, nor its only copy dropped. */
static void test_unreadable(void) {
	char dir[300], file[300], tmp[310];
	strcpy(dir, wdir("unreadable"));
	strcpy(file, wdir("unreadable/test"));
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);
	fresh_dir(dir);
	struct settings *s = settings_open(&ns_v1, dir, NULL);
	CHECK_INT(settings_set_int(s, K_VOLUME, 2), 0);
	settings_close(s);
	for (int only_tmp = 0; only_tmp < 2; only_tmp++) {
		if (only_tmp)
			CHECK_INT(rename(file, tmp), 0);
		fail_read = true;
		s = settings_open(&ns_v1, dir, NULL);
		fail_read = false;
		CHECK_INT(settings_get_int(s, K_VOLUME), 5);
		CHECK_INT(settings_set_int(s, K_VOLUME, 4), -EIO);
		CHECK_INT(settings_get_int(s, K_VOLUME), 5);
		settings_close(s);
		s = settings_open(&ns_v1, dir, NULL);
		CHECK_INT(settings_get_int(s, K_VOLUME), 2);
		settings_close(s);
	}
	/* A reset still starts over. */
	fail_read = true;
	s = settings_open(&ns_v1, dir, NULL);
	fail_read = false;
	CHECK_INT(settings_reset(s), 0);
	CHECK_INT(settings_set_int(s, K_VOLUME, 4), 0);
	settings_close(s);
}

static void test_migration(void) {
	char dir[300];
	strcpy(dir, wdir("migrate"));
	struct settings_info info;
	char buf[32];

	fresh_dir(dir);
	struct settings *s = settings_open(&ns_v1, dir, NULL);
	settings_set_int(s, K_VOLUME, 7);
	settings_set_bool(s, K_MUTED, true);
	settings_close(s);

	migrations = 0;
	s = settings_open(&ns_v2, dir, NULL);
	settings_get_info(s, &info);
	CHECK(info.migrated && info.file_version == 1);
	CHECK_INT(migrations, 1);
	CHECK_INT(settings_get_int(s, K_VOLUME_PCT), 70);
	CHECK(settings_get_bool(s, K_MUTED)); /* same id and type: kept */
	settings_get_str(s, K_NAME, buf, sizeof(buf));
	CHECK_STR(buf, "FW89"); /* never set: the new default */
	settings_close(s);

	/* saved as version 2: no second migration */
	s = settings_open(&ns_v2, dir, NULL);
	settings_get_info(s, &info);
	CHECK(!info.migrated && info.file_version == 2);
	CHECK_INT(migrations, 1);
	CHECK_INT(settings_get_int(s, K_VOLUME_PCT), 70);
	settings_close(s);

	/* a migration that fails falls back to the defaults */
	fresh_dir(dir);
	s = settings_open(&ns_v1, dir, NULL);
	settings_set_int(s, K_VOLUME, 7);
	settings_set_bool(s, K_MUTED, true);
	settings_close(s);
	s = settings_open(&ns_v2_fail, dir, NULL);
	settings_get_info(s, &info);
	CHECK(info.migrated);
	CHECK_INT(settings_get_int(s, K_VOLUME_PCT), 50);
	CHECK(!settings_get_bool(s, K_MUTED));
	settings_close(s);

	/* a file from a newer firmware is read as far as the keys match, and not rewritten */
	fresh_dir(dir);
	s = settings_open(&ns_v3, dir, NULL);
	settings_set_int(s, K_VOLUME, 9);
	settings_close(s);
	s = settings_open(&ns_v1, dir, NULL);
	settings_get_info(s, &info);
	CHECK(!info.migrated && info.file_version == 3);
	CHECK_INT(settings_get_int(s, K_VOLUME), 9);
	settings_close(s);
	s = settings_open(&ns_v3, dir, NULL);
	settings_get_info(s, &info);
	CHECK_INT(info.file_version, 3);
	settings_close(s);
}

static void test_notify(void) {
	char dir[300];
	strcpy(dir, wdir("notify"));
	struct bus *setter = bus_open(BUS_EP_TEST0, 0), *watcher = bus_open(BUS_EP_TEST1, 0);
	struct settings_changed c;
	struct bus_msg m;

	fresh_dir(dir);
	CHECK(setter && watcher);
	bus_subscribe(watcher, BUS_TOPIC_SETTINGS);
	struct settings *s = settings_open(&ns_v1, dir, setter);
	struct settings *quiet = settings_open(&ns_v1, dir, NULL);

	CHECK_INT(settings_set_int(s, K_VOLUME, 3), 0);
	CHECK_INT(bus_poll(watcher, &m), (int)sizeof(c));
	memcpy(&c, m.data, sizeof(c));
	CHECK_INT(m.h.type, SETTINGS_EVT_CHANGED);
	CHECK_INT(m.h.sender, BUS_EP_TEST0);
	CHECK_INT(c.ns, SETTINGS_NS_TEST);
	CHECK_INT(c.key, K_VOLUME);
	CHECK_INT(settings_set_int(s, K_VOLUME, 3), 0); /* unchanged: no event */
	CHECK_INT(settings_set_int(s, K_VOLUME, 11), -ERANGE);
	CHECK_INT(bus_poll(watcher, &m), -EAGAIN);
	CHECK_INT(settings_set_str(quiet, K_NAME, "q"), 0); /* a handle without a bus */
	CHECK_INT(bus_poll(watcher, &m), -EAGAIN);
	CHECK_INT(settings_reset(s), 0);
	CHECK_INT(bus_poll(watcher, &m), (int)sizeof(c));
	memcpy(&c, m.data, sizeof(c));
	CHECK_INT(c.key, SETTINGS_KEY_ALL);

	settings_close(s);
	settings_close(quiet);
	bus_close(setter);
	bus_close(watcher);
}

static void test_sharing(void) {
	char dir[300], other[300];
	strcpy(dir, wdir("share"));
	strcpy(other, wdir("share2"));

	fresh_dir(dir);
	fresh_dir(other);
	struct settings *a = settings_open(&ns_v1, dir, NULL);
	struct settings *b = settings_open(&ns_v1, dir, NULL);
	struct settings *c = settings_open(&ns_v1, other, NULL);
	CHECK_INT(settings_set_int(a, K_VOLUME, 1), 0);
	CHECK_INT(settings_get_int(b, K_VOLUME), 1);
	CHECK_INT(settings_get_int(c, K_VOLUME), 5);
	settings_close(a);
	CHECK_INT(settings_set_int(b, K_VOLUME, 2), 0);
	CHECK_INT(settings_get_int(b, K_VOLUME), 2);
	settings_close(b);
	settings_close(c);
}

struct writer {
	struct settings *s;
	uint16_t key;
	int n;
};

static void *write_many(void *arg) {
	struct writer *w = arg;
	for (int i = 1; i <= w->n; i++) {
		if (w->key == K_NAME) {
			char v[16];
			snprintf(v, sizeof(v), "name %d", i);
			CHECK_INT(settings_set_str(w->s, K_NAME, v), 0);
		} else {
			CHECK_INT(settings_set_int(w->s, w->key, i), 0);
		}
	}
	return NULL;
}

static void test_threads(void) {
	char dir[300];
	strcpy(dir, wdir("threads"));
	struct writer w[2];
	pthread_t th[2];

	fresh_dir(dir);
	w[0] = (struct writer){settings_open(&ns_v1, dir, NULL), K_COUNTER, 200};
	w[1] = (struct writer){settings_open(&ns_v1, dir, NULL), K_NAME, 200};
	for (int i = 0; i < 2; i++)
		pthread_create(&th[i], NULL, write_many, &w[i]);
	for (int i = 0; i < 2; i++)
		pthread_join(th[i], NULL);
	for (int i = 0; i < 2; i++)
		settings_close(w[i].s);
	CHECK_INT(run("check", dir, "5", "200"), 0);
	CHECK_INT(run("checkstr", dir, "3", "name 200"), 0);
}

static void test_dirs(void) {
	/* No default directory, and the missing parents are made. */
	CHECK(settings_open(&ns_v1, NULL, NULL) == NULL && errno == EINVAL);
	fresh_dir(wdir("deep"));
	struct settings *s = settings_open(&ns_v1, wdir("deep/er/settings"), NULL);
	CHECK(s != NULL);
	CHECK_INT(settings_set_int(s, K_VOLUME, 6), 0);
	settings_close(s);
	CHECK(exists(wdir("deep/er/settings/test")));
}

int main(int argc, char **argv) {
	char prefix[24];

	if (argc >= 4 && !strcmp(argv[1], "child"))
		return child(argc, argv);
	if (argc != 2) {
		fprintf(stderr, "usage: test_settings WORKDIR\n");
		return 2;
	}
	if (!realpath(argv[0], self)) {
		perror(argv[0]);
		return 2;
	}
	char real[4096];
	mkdir(argv[1], 0755);
	if (!realpath(argv[1], real) || strlen(real) >= 120) {
		fprintf(stderr, "%s: no such directory, or its path is too long\n", argv[1]);
		return 2;
	}
	strcpy(work, real);
	snprintf(prefix, sizeof(prefix), "/fw89s%d.", (int)getpid());
	bus_set_prefix(prefix);

	test_tables();
	test_values();
	test_reboot();
	test_cuts();
	test_crashes();
	test_damage();
	test_unreadable();
	test_migration();
	test_notify();
	test_sharing();
	test_threads();
	test_dirs();
	return check_result("test_settings");
}
