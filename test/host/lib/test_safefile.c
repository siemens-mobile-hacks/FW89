/* SPDX-License-Identifier: MIT */
/*
 * lib/safefile: updates, recovery and a power cut (or a failing call) at every step of an update
 * and of the recovery after it (cut.h). Whatever the cut, a reader must then find the old version
 * or the new one, never a damaged or empty file, and once an update has returned 0 only the new.
 * Usage: test_safefile WORKDIR
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "cut.h"
#include "safefile/safefile.h"

/* A version: "SFT1", u32 payload length, payload. */
#define MAGIC "SFT1"

static char work[200], file[260], tmp[264];

static size_t make_version(uint8_t *buf, char tag, size_t len) {
	memcpy(buf, MAGIC, 4);
	memcpy(buf + 4, &(uint32_t){(uint32_t)len}, 4);
	memset(buf + 8, tag, len);
	return len + 8;
}

static bool valid(const char *path, void *ctx) {
	uint8_t buf[4096];
	int fd = open(path, O_RDONLY);
	ssize_t n = fd >= 0 ? read(fd, buf, sizeof(buf)) : -1;
	uint32_t len;

	(*(int *)ctx)++;
	if (fd >= 0)
		close(fd);
	if (n < 8 || memcmp(buf, MAGIC, 4))
		return false;
	memcpy(&len, buf + 4, 4);
	return (size_t)n == len + 8;
}

static bool exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0;
}

static void write_raw(const char *path, const void *data, size_t n) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && write(fd, data, n) == (ssize_t)n);
	close(fd);
}

/*
 * What a reader finds after recovery: the tag of a valid version ('O' old, 'N' new), '-' for no
 * file, '?' for anything else. Checks that no .tmp is left.
 */
static char reader(void) {
	uint8_t buf[4096];
	int calls = 0;
	int fd = safefile_open(file, valid, &calls);

	CHECK(!exists(tmp));
	if (fd == -ENOENT)
		return '-';
	if (fd < 0)
		return '?';
	ssize_t n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n < 9 || memcmp(buf, MAGIC, 4) || buf[n - 1] != buf[8])
		return '?';
	uint32_t len;
	memcpy(&len, buf + 4, 4);
	return (size_t)n == len + 8 ? (char)buf[8] : '?';
}

static void reset(char old, bool stale_tmp) {
	uint8_t buf[600];
	unlink(file);
	unlink(tmp);
	if (old)
		write_raw(file, buf, make_version(buf, old, 300));
	if (stale_tmp)
		write_raw(tmp, buf, make_version(buf, 'S', 200)); /* complete, but older than file */
}

/* The update under test: the new version in three writes. */
static int update(void *ctx) {
	uint8_t buf[600];
	size_t n = make_version(buf, 'N', 517);
	struct safefile f;
	(void)ctx;

	if (safefile_begin(&f, file) < 0) {
		safefile_abort(&f);
		return 1;
	}
	safefile_write(&f, buf, 8);
	safefile_write(&f, buf + 8, 200);
	safefile_write(&f, buf + 208, n - 208);
	return safefile_commit(&f) == 0 ? 0 : 2;
}

static int recover(void *ctx) {
	int calls = 0;
	(void)ctx;
	int r = safefile_recover(file, valid, &calls);
	return r == SAFEFILE_PRESENT || r == SAFEFILE_RECOVERED ? 0 : r == -ENOENT ? 1 : 2;
}

static void test_basic(void) {
	uint8_t buf[600], back[600];
	int calls = 0;

	reset(0, false);
	CHECK_INT(safefile_recover(file, valid, &calls), -ENOENT);
	CHECK_INT(safefile_open(file, valid, &calls), -ENOENT);
	CHECK_INT(calls, 0);
	size_t n = make_version(buf, 'A', 40);
	CHECK_INT(safefile_replace(file, buf, n), 0);
	CHECK(!exists(tmp));
	int fd = safefile_open(file, valid, &calls);
	CHECK(fd >= 0);
	CHECK_INT(read(fd, back, sizeof(back)), n);
	CHECK(!memcmp(back, buf, n));
	close(fd);
	n = make_version(buf, 'B', 1);
	CHECK_INT(safefile_replace(file, buf, n), 0);
	CHECK_INT(reader(), 'B');
	CHECK_INT(calls, 0);

	/* A valid .tmp next to the file is stale: removed, the file wins. */
	reset('O', true);
	CHECK_INT(safefile_recover(file, valid, &calls), SAFEFILE_PRESENT);
	CHECK(!exists(tmp));
	CHECK_INT(calls, 0);
	/* Only a valid .tmp: the rename is finished. */
	reset(0, true);
	CHECK_INT(safefile_recover(file, valid, &calls), SAFEFILE_RECOVERED);
	CHECK_INT(calls, 1);
	CHECK(exists(file) && !exists(tmp));
	CHECK_INT(reader(), 'S');
	/* Only an invalid .tmp: removed. */
	reset(0, false);
	write_raw(tmp, MAGIC "\x10\0\0\0abc", 11);
	CHECK_INT(safefile_recover(file, valid, &calls), -ENOENT);
	CHECK(!exists(tmp));
	write_raw(tmp, "", 0);
	CHECK_INT(safefile_open(file, valid, &calls), -ENOENT);
	CHECK(!exists(tmp));

	/* Abort leaves the old version and no .tmp. */
	reset('O', false);
	struct safefile f;
	CHECK_INT(safefile_begin(&f, file), 0);
	CHECK_INT(safefile_write(&f, "xyz", 3), 0);
	safefile_abort(&f);
	CHECK(!exists(tmp));
	CHECK_INT(reader(), 'O');

	/* Removing the old version fails: it stays, and the .tmp goes. */
	reset('O', false);
	CHECK_INT(safefile_begin(&f, file), 0);
	CHECK_INT(safefile_write(&f, "SFT1\x01\0\0\0S", 9), 0);
	cut_arm(2, CUT_FAIL); /* fsync, then the unlink of the target */
	CHECK_INT(safefile_commit(&f), -EIO);
	cut_arm(0, CUT_STOP);
	CHECK(exists(file) && !exists(tmp));
	CHECK_INT(reader(), 'O');
	/* A taken name is never replaced by rename() itself. */
	reset('O', false);
	CHECK_INT(safefile_begin(&f, file), 0);
	CHECK_INT(safefile_write(&f, "SFT1\x01\0\0\0T", 9), 0);
	CHECK_INT(close(f.fd), 0);
	f.fd = -1;
	CHECK(rename(tmp, file) < 0 && errno == EEXIST);
	CHECK_INT(reader(), 'O');
	unlink(tmp);
	/* A rename that fails after removing the file, and again when retried: the .tmp stays. */
	reset('O', false);
	CHECK_INT(safefile_begin(&f, file), 0);
	CHECK_INT(safefile_write(&f, "SFT1\x01\0\0\0R", 9), 0);
	cut_arm(3, CUT_FAIL_ALL); /* fsync, unlink of the target, then the renames */
	CHECK_INT(safefile_commit(&f), -EIO);
	cut_arm(0, CUT_STOP);
	CHECK(!exists(file) && exists(tmp));
	CHECK_INT(reader(), 'R');
	/* Retried successfully: the new version is in place. */
	reset('O', false);
	CHECK_INT(safefile_begin(&f, file), 0);
	CHECK_INT(safefile_write(&f, "SFT1\x01\0\0\0Q", 9), 0);
	cut_arm(3, CUT_FAIL);
	CHECK_INT(safefile_commit(&f), 0);
	cut_arm(0, CUT_STOP);
	CHECK(exists(file) && !exists(tmp));
	CHECK_INT(reader(), 'Q');
	/* Failing writes, fsync or close: the old version and no .tmp. */
	for (unsigned k = 1; k <= 2; k++) {
		reset('O', false);
		CHECK_INT(safefile_begin(&f, file), 0);
		cut_arm(k, CUT_FAIL);
		CHECK_INT(safefile_write(&f, "SFT1\x01\0\0\0P", 9), k == 1 ? -EIO : 0);
		CHECK_INT(safefile_write(&f, "", 0), k == 1 ? -EIO : 0);
		CHECK_INT(safefile_commit(&f), -EIO);
		cut_arm(0, CUT_STOP);
		CHECK(!exists(tmp));
		CHECK_INT(reader(), 'O');
	}

	/* Names: too long, no directory part, a file in the root. */
	char longp[SAFEFILE_PATH_MAX];
	memset(longp, 'a', sizeof(longp) - 1);
	longp[sizeof(longp) - 1] = '\0';
	CHECK_INT(safefile_replace(longp, "x", 1), -ENAMETOOLONG);
	CHECK_INT(safefile_recover(longp, valid, &calls), -ENAMETOOLONG);
	CHECK_INT(safefile_begin(&f, ""), -ENAMETOOLONG);
	safefile_abort(&f);
	CHECK_INT(safefile_commit(&f), -ENAMETOOLONG);
	char cwd[300];
	CHECK(getcwd(cwd, sizeof(cwd)) != NULL);
	CHECK_INT(chdir(work), 0);
	CHECK_INT(safefile_replace("plain", "x", 1), 0);
	CHECK(exists("plain") && !exists("plain.tmp"));
	CHECK_INT(chdir(cwd), 0);
	CHECK_INT(safefile_replace("/proc/self/fw89-safefile", "x", 1) < 0, 1);
	CHECK_INT(safefile_recover("/fw89-nonexistent-dir/x", valid, &calls), -ENOENT);
	CHECK_INT(safefile_tmp_path("/a", tmp, 6), -ENAMETOOLONG);
	CHECK_INT(safefile_tmp_path("/a", tmp, 7), 0);
	CHECK_STR(tmp, "/a.tmp");
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);
}

/*
 * Every step of an update from each starting state, cut (whole or half write) or failing; then
 * a reader, with a cut at every step of its recovery first.
 */
static void test_cuts(void) {
	static const struct {
		char old;
		bool stale;
	} starts[] = {{0, false}, {'O', false}, {'O', true}, {0, true}};
	static const enum cut_mode modes[] = {CUT_STOP, CUT_HALF, CUT_FAIL};
	unsigned runs = 0, recovered_cuts = 0, new_after_cut = 0;

	for (size_t s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
		for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
			for (unsigned n = 1;; n++) {
				int ret = -1;
				reset(starts[s].old, starts[s].stale);
				enum cut_result r = cut_run(n, modes[m], update, NULL, &ret);
				CHECK(r != CUT_ERROR);
				if (r == CUT_NOT_REACHED) {
					CHECK_INT(ret, 0);
					CHECK_INT(reader(), 'N');
					break;
				}
				runs++;
				/* The state the cut left, saved to replay the recovery with cuts. */
				bool had_file = exists(file), had_tmp = exists(tmp);
				uint8_t fbuf[600], tbuf[600];
				ssize_t fn = 0, tn = 0;
				int fd;
				if (had_file && (fd = open(file, O_RDONLY)) >= 0) {
					fn = read(fd, fbuf, sizeof(fbuf));
					close(fd);
				}
				if (had_tmp && (fd = open(tmp, O_RDONLY)) >= 0) {
					tn = read(fd, tbuf, sizeof(tbuf));
					close(fd);
				}
				char got = reader();
				char want_old = starts[s].old ? starts[s].old : '-';
				if (got != want_old && got != 'N')
					fprintf(stderr, "start %zu mode %zu step %u: reader found '%c'\n", s, m, n,
					        got);
				CHECK(got == want_old || got == 'N');
				if (r == CUT_FAILED && ret == 0)
					CHECK_INT(got, 'N');
				if (r == CUT_FAILED && ret != 0)
					CHECK_INT(got, want_old);
				if (r == CUT_CUT && got == 'N')
					new_after_cut++;
				if (!had_file && had_tmp && got != '-')
					recovered_cuts++;

				/* Cuts inside the recovery must end in the same result. */
				for (unsigned k = 1;; k++) {
					unlink(file);
					unlink(tmp);
					if (had_file)
						write_raw(file, fbuf, (size_t)fn);
					if (had_tmp)
						write_raw(tmp, tbuf, (size_t)tn);
					enum cut_result rr = cut_run(k, CUT_STOP, recover, NULL, NULL);
					CHECK(rr == CUT_CUT || rr == CUT_NOT_REACHED);
					CHECK_INT(reader(), got);
					if (rr != CUT_CUT)
						break;
				}
			}
		}
	}
	printf("RESULT safefile cut_runs=%u recovered_from_tmp=%u new_after_cut=%u\n", runs,
	        recovered_cuts, new_after_cut);
	CHECK(runs > 30);
	CHECK(recovered_cuts > 0);
}

int main(int argc, char **argv) {
	if (argc != 2) {
		fprintf(stderr, "usage: test_safefile WORKDIR\n");
		return 2;
	}
	char real[4096];
	mkdir(argv[1], 0755);
	if (!realpath(argv[1], real) || strlen(real) >= 180) {
		fprintf(stderr, "%s: no such directory, or its path is too long\n", argv[1]);
		return 2;
	}
	strcpy(work, real);
	snprintf(file, sizeof(file), "%s/f", work);
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);
	test_basic();
	test_cuts();
	return check_result("test_safefile");
}
