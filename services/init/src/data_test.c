/* SPDX-License-Identifier: MIT */
/*
 * Debug commands for /data (test/emu/nor_data.py), also used on /card
 * (test/emu/card_test.py):
 *
 *   fw89 fs write PATH SIZE SEED   a file of SIZE pseudo-random bytes from SEED (write, fill
 *                                  and touch make the missing folders of PATH or DIR)
 *   fw89 fs check PATH SIZE SEED   compares a file with what write would have written
 *   fw89 fs fill DIR N SIZE [MAX]  N files DIR/sNNN of SIZE bytes (settings-sized files), or of
 *                                  pseudo-random sizes from SIZE to MAX
 *   fw89 fs rm PATH                a file, or a directory and the files in it
 *   fw89 fs touch PATH             a new empty file (PATH may hold spaces, as rm's)
 *   fw89 fs mv FROM TO             rename(): a taken TO is refused (EEXIST), never replaced
 *   fw89 fs df [PATH]              blocks in use of /data's file system, or of PATH's
 *   fw89 fs ls DIR
 *   fw89 fs tree [DIR]             every directory and file under DIR (default /data)
 *   fw89 fs stress F               rewrites F files round-robin and a settings file until
 *                                  reset (power-cut test)
 *   fw89 fs verify F               checks the stress files and the settings after a restart
 *   fw89 fs rate SECONDS F         the stress pattern in a fresh /data/fw89var/test/rate for
 *                                  SECONDS of phone time: updates per 5 s window
 *   fw89 rww SECONDS HOLD_US       the read-while-write proof (not in RAM-boot images: their
 *                                  /data is in RAM and they have no flash writer)
 *
 * The fs commands run at FS_PRIORITY, the background writers' level (D127); "fw89 fs -p PRIO ..."
 * runs one at PRIO (test/emu/disk_fill_test.py fills /data at the UI's 100).
 *
 * Serial lines, one per result, all starting "fs: " or "rww: ":
 *   fs: write PATH SIZE ok | fs: check PATH ok | bad | missing
 *   fs: fill N ok bytes <total> | fs: rm PATH ok | fs: touch PATH ok | fs: mv FROM ok
 *   fs: df blocks <total> used <used> bsize <bytes>, then fs: df avail <blocks>
 *   fs: ls NAME SIZE
 *   fs: tree PATH/ dir | fs: tree PATH SIZE, then fs: tree done files <n> bytes <n>
 *   fs: stress start <i0>, then fs: stress <i> after each completed rewrite
 *   fs: verify <k> <version> [tmp] | fs: verify <k> missing | fs: verify <k> BAD
 *     (tmp: the version was in fNN.tmp because its rename was cut; reading completed it)
 *   fs: verify settings <version> [tmp] | fs: verify settings default | fs: verify settings BAD
 *   fs: verify done ok <n> bad <n> missing <n> max <version>
 *   fs: rate <end of window, s> <updates in the window>, then fs: rate done <n> in <ms>
 *   rww: ops <n> at <lo>-<hi> hold <us> tick <us> busy <us> of <us> ticks <n> expected <n>
 *        OK | FAIL     (lo-hi: the flash addresses the operations touched)
 *   fs: FAIL <what> <errno>
 *
 * A stress file k holds version i (i % F == k): a 16-byte header (magic, k, i, size) and then
 * size - 16 pseudo-random bytes seeded by i. After file i, stress saves i as the "version" of the
 * lib/settings namespace "settings" in /data/fw89var/test/stress (default -1). Both go through
 * lib/safefile (D28): written to a .tmp and renamed, and a reader that finds no file takes a
 * valid .tmp. After a power cut every file and the settings must then hold the last version
 * written before the cut, or the one in flight. Neither step alone is atomic: rename() refuses a
 * taken name, as the phone's firmware does (NuttX patch 0007, D28), so safefile removes the old
 * version first, and opening with O_TRUNC truncates at once.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include <platform/flashmap.h>
#include <platform/paths.h>

#include "debug_cmd.h"
#include "path/changed.h"
#include "safefile/safefile.h"
#include "settings/settings.h"

#define STRESS_DIR   FW89_VAR_TEST "/stress"
#define RATE_DIR     FW89_VAR_TEST "/rate"
#define STRESS_MAGIC 0x53543839u /* "ST89" */
#define STRESS_MAX   64
#define CHUNK        512

static uint8_t g_buf[CHUNK];
static uint8_t g_ref[CHUNK];

static uint32_t rng_next(uint32_t *s) {
	uint32_t x = *s;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return *s = x;
}

static void rng_fill(uint32_t *s, uint8_t *p, size_t n) {
	for (size_t i = 0; i < n; i++)
		p[i] = (uint8_t)rng_next(s);
}

static uint32_t seed_of(uint32_t seed) {
	return seed * 2654435761u + 0x9E3779B9u;
}

enum {
	K_VERSION = 1,
	K_LABEL = 2
};

static const struct settings_key stress_keys[] = {
        SETTINGS_KEY_INT(K_VERSION, "version", -1, -1, INT32_MAX),
        SETTINGS_KEY_STR(K_LABEL, "label", "", 32),
};
static const struct settings_ns stress_ns = {"settings", SETTINGS_NS_TEST, 1, stress_keys, 2, NULL};

static int fail(const char *what) {
	printf("fs: FAIL %s %d\n", what, errno);
	return -1;
}

/* Writes size bytes to fd: the header (if any) then the stream of seed. */
static int write_stream(int fd, const uint8_t *head, size_t hlen, size_t size, uint32_t seed) {
	uint32_t s = seed_of(seed);
	size_t done = 0;

	while (done < size) {
		size_t n = size - done < CHUNK ? size - done : CHUNK;
		size_t h = 0;
		if (done < hlen) {
			h = hlen - done < n ? hlen - done : n;
			memcpy(g_buf, head + done, h);
		}
		rng_fill(&s, g_buf + h, n - h);
		if (write(fd, g_buf, n) != (ssize_t)n)
			return -1;
		done += n;
	}
	return 0;
}

/* write, touch and fill make the folders they write into (FW89_VAR's switches: D113). */
static void parent_dirs(const char *path) {
	char dir[SAFEFILE_PATH_MAX];
	const char *slash = strrchr(path, '/');

	if (!slash || slash == path || (size_t)(slash - path) >= sizeof(dir))
		return;
	memcpy(dir, path, (size_t)(slash - path));
	dir[slash - path] = '\0';
	safefile_mkdirs(dir);
}

static int write_file(
        const char *path, const uint8_t *head, size_t hlen, size_t size, uint32_t seed) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (fd < 0)
		return -1;
	int r = write_stream(fd, head, hlen, size, seed);
	return close(fd) < 0 || r < 0 ? -1 : 0;
}

/* 0 if the file holds exactly size bytes of seed's stream after skip bytes, 1 if not, -1 if
 * it can't be read. */
static int compare_open(int fd, size_t skip, size_t size, uint32_t seed) {
	uint32_t s = seed_of(seed);
	int ret = 0;

	if (lseek(fd, (off_t)skip, SEEK_SET) != (off_t)skip)
		return 1;
	size_t done = skip;
	while (done < size && ret == 0) {
		size_t n = size - done < CHUNK ? size - done : CHUNK;
		rng_fill(&s, g_ref, n);
		if (read(fd, g_buf, n) != (ssize_t)n || memcmp(g_buf, g_ref, n))
			ret = 1;
		done += n;
	}
	if (ret == 0 && read(fd, g_buf, 1) != 0)
		ret = 1;
	return ret;
}

static int compare_file(const char *path, size_t skip, size_t size, uint32_t seed) {
	int fd = open(path, O_RDONLY);
	int ret = fd < 0 ? -1 : compare_open(fd, skip, size, seed);

	if (fd >= 0)
		close(fd);
	return ret;
}

static int fs_rm(const char *path) {
	struct stat st;

	if (stat(path, &st) < 0)
		return -1;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *e;
		char sub[320];
		if (!d)
			return -1;
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
			fs_rm(sub);
		}
		closedir(d);
		return rmdir(path);
	}
	return unlink(path);
}

/* Prints every directory and file under path; *files and *bytes count the files. */
static int fs_tree(const char *path, unsigned *files, unsigned long *bytes) {
	DIR *d = opendir(path);
	struct dirent *e;
	struct stat st;
	char sub[320];

	if (!d)
		return -1;
	printf("fs: tree %s/ dir\n", path);
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
		if (stat(sub, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			fs_tree(sub, files, bytes);
		} else {
			printf("fs: tree %s %lu\n", sub, (unsigned long)st.st_size);
			(*files)++;
			*bytes += (unsigned long)st.st_size;
		}
	}
	closedir(d);
	return 0;
}

static size_t stress_size(uint32_t i) {
	return 16 + (i * 7919u) % 3000u;
}

/* Reads one stress file of slot k: its version, or -1 missing, -2 damaged. */
static long stress_read_file(const char *path, unsigned k) {
	uint32_t head[4];
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, head, sizeof(head));
	close(fd);
	if (n != (ssize_t)sizeof(head) || head[0] != STRESS_MAGIC || head[1] != k ||
	        head[3] != stress_size(head[2]))
		return -2;
	if (compare_file(path, sizeof(head), head[3], head[2]) != 0)
		return -2;
	return (long)head[2];
}

static bool stress_tmp_ok(const char *tmp, void *ctx) {
	return stress_read_file(tmp, *(unsigned *)ctx) >= 0;
}

/* True if path is missing and path.tmp exists: a cut fell inside its rename. */
static bool only_tmp(const char *path) {
	char tmp[64];
	struct stat st;

	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	return stat(path, &st) < 0 && stat(tmp, &st) == 0;
}

/* Reads stress file k after lib/safefile's recovery: its version, or -1 missing, -2 damaged. */
static long stress_read(unsigned k, int *tmp) {
	char path[48];

	snprintf(path, sizeof(path), STRESS_DIR "/f%02u", k);
	*tmp = only_tmp(path);
	int r = safefile_recover(path, stress_tmp_ok, &k);
	if (r == -ENOENT)
		return -1;
	return r < 0 ? -2 : stress_read_file(path, k);
}

/* The settings' version: -1 for the defaults (no file), -2 for a damaged file. */
static long settings_version(int *tmp) {
	struct settings_info info;

	*tmp = only_tmp(STRESS_DIR "/settings");
	struct settings *s = settings_open(&stress_ns, STRESS_DIR, NULL);
	if (!s)
		return -2;
	settings_get_info(s, &info);
	long v = info.damaged ? -2 : settings_get_int(s, K_VERSION);
	settings_close(s);
	return v;
}

static int stress_verify(unsigned files, int quiet, long *max) {
	unsigned ok = 0, bad = 0, missing = 0;

	*max = -1;
	for (unsigned k = 0; k < files; k++) {
		int tmp;
		long v = stress_read(k, &tmp);
		if (v >= 0) {
			ok++;
			if (v > *max)
				*max = v;
			if (!quiet)
				printf("fs: verify %u %ld%s\n", k, v, tmp ? " tmp" : "");
		} else if (v == -1) {
			missing++;
			if (!quiet)
				printf("fs: verify %u missing\n", k);
		} else {
			bad++;
			if (!quiet)
				printf("fs: verify %u BAD\n", k);
		}
	}
	int tmp;
	long v = settings_version(&tmp);
	if (v == -2)
		bad++;
	if (!quiet) {
		if (v >= 0)
			printf("fs: verify settings %ld%s\n", v, tmp ? " tmp" : "");
		else
			printf("fs: verify settings %s\n", v == -1 ? "default" : "BAD");
		printf("fs: verify done ok %u bad %u missing %u max %ld\n", ok, bad, missing, *max);
	}
	return bad ? -1 : 0;
}

/* Writes version i of stress file i % files in dir through lib/safefile. */
static int stress_write(const char *dir, unsigned files, uint32_t i) {
	unsigned k = i % files;
	uint32_t head[4] = {STRESS_MAGIC, k, i, (uint32_t)stress_size(i)};
	char path[48];
	struct safefile f;

	snprintf(path, sizeof(path), "%s/f%02u", dir, k);
	if (safefile_begin(&f, path) < 0)
		return -1;
	if (write_stream(f.fd, (const uint8_t *)head, sizeof(head), head[3], i) < 0) {
		safefile_abort(&f);
		return -1;
	}
	return safefile_commit(&f);
}

static int stress(unsigned files) {
	long max;

	safefile_mkdirs(STRESS_DIR);
	stress_verify(files, 1, &max);
	struct settings *s = settings_open(&stress_ns, STRESS_DIR, NULL);
	if (!s || settings_set_str(s, K_LABEL, "FW89 power-cut test") < 0)
		return fail("stress settings");
	uint32_t i = (uint32_t)(max + 1);
	printf("fs: stress start %lu\n", (unsigned long)i);
	fflush(stdout);
	for (;; i++) {
		if (stress_write(STRESS_DIR, files, i) < 0 ||
		        settings_set_int(s, K_VERSION, (int32_t)i) < 0)
			return fail("stress");
		printf("fs: stress %lu\n", (unsigned long)i);
		fflush(stdout);
	}
}

static uint32_t ms_since(const struct timespec *t0) {
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)((t.tv_sec - t0->tv_sec) * 1000 + (t.tv_nsec - t0->tv_nsec) / 1000000);
}

/* The stress pattern for SECONDS of phone time in a fresh directory, counted per 5 s window. */
static int rate(unsigned seconds, unsigned files) {
	struct timespec t0;
	unsigned long total = 0, window = 0;
	uint32_t next = 5000;

	fs_rm(RATE_DIR);
	safefile_mkdirs(RATE_DIR);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (uint32_t i = 0;; i++) {
		if (stress_write(RATE_DIR, files, i) < 0)
			return fail("rate");
		total++;
		window++;
		uint32_t ms = ms_since(&t0);
		if (ms < next)
			continue;
		printf("fs: rate %lu s %lu\n", (unsigned long)(next / 1000), window);
		fflush(stdout);
		window = 0;
		next += 5000;
		if (next > seconds * 1000u) {
			printf("fs: rate done %lu in %lu ms\n", total, (unsigned long)ms);
			return 0;
		}
	}
}

static int df(const char *path) {
	struct statfs st;

	if (statfs(path, &st) < 0)
		return fail("statfs");
	printf("fs: df blocks %lu used %lu bsize %lu\n", (unsigned long)st.f_blocks,
	        (unsigned long)(st.f_blocks - st.f_bfree), (unsigned long)st.f_bsize);
	printf("fs: df avail %lu\n", (unsigned long)st.f_bavail);
	return 0;
}

/* The console splits at spaces: a path is the rest of the arguments, joined again. */
static const char *rest_path(int argc, char *argv[], int from, char *buf, size_t cap) {
	size_t len = 0;
	buf[0] = '\0';
	for (int i = from; i < argc; i++) {
		int w = snprintf(buf + len, cap - len, "%s%s", i > from ? " " : "", argv[i]);
		if (w < 0 || (size_t)w >= cap - len) {
			errno = ENAMETOOLONG;
			return NULL;
		}
		len += (size_t)w;
	}
	return buf;
}

static int fs_run(int argc, char *argv[]) {
	char joined[320];
	if (argc >= 5 && !strcmp(argv[1], "write")) {
		size_t size = strtoul(argv[3], NULL, 0);
		parent_dirs(argv[2]);
		if (write_file(argv[2], NULL, 0, size, strtoul(argv[4], NULL, 0)) < 0)
			return fail("write");
		printf("fs: write %s %zu ok\n", argv[2], size);
	} else if (argc >= 5 && !strcmp(argv[1], "check")) {
		int r = compare_file(argv[2], 0, strtoul(argv[3], NULL, 0), strtoul(argv[4], NULL, 0));
		printf("fs: check %s %s\n", argv[2], r == 0 ? "ok" : r < 0 ? "missing" : "bad");
	} else if (argc >= 5 && !strcmp(argv[1], "fill")) {
		unsigned n = strtoul(argv[3], NULL, 0);
		size_t size = strtoul(argv[4], NULL, 0);
		size_t max = argc >= 6 ? strtoul(argv[5], NULL, 0) : size;
		uint32_t s = seed_of(n);
		unsigned long total = 0;
		char path[96];
		safefile_mkdirs(argv[2]);
		for (unsigned i = 0; i < n; i++) {
			size_t len = max > size ? size + rng_next(&s) % (max - size + 1) : size;
			snprintf(path, sizeof(path), "%s/s%03u", argv[2], i);
			if (write_file(path, NULL, 0, len, i) < 0)
				return fail("fill");
			total += len;
		}
		printf("fs: fill %u ok bytes %lu\n", n, total);
	} else if (argc >= 3 && !strcmp(argv[1], "rm")) {
		const char *path = rest_path(argc, argv, 2, joined, sizeof(joined));
		if (!path || fs_rm(path) < 0)
			return fail("rm");
		path_changed(path);
		printf("fs: rm %s ok\n", path);
	} else if (argc >= 3 && !strcmp(argv[1], "touch")) {
		const char *path = rest_path(argc, argv, 2, joined, sizeof(joined));
		if (path)
			parent_dirs(path);
		int fd = path ? open(path, O_WRONLY | O_CREAT | O_EXCL, 0644) : -1;
		if (fd < 0 || close(fd) < 0)
			return fail("touch");
		path_changed(path);
		printf("fs: touch %s ok\n", path);
	} else if (argc >= 4 && !strcmp(argv[1], "mv")) {
		if (rename(argv[2], argv[3]) < 0)
			return fail("mv");
		path_changed(argv[2]);
		path_changed(argv[3]);
		printf("fs: mv %s ok\n", argv[2]);
	} else if (argc >= 2 && !strcmp(argv[1], "df")) {
		return df(argc >= 3 ? argv[2] : "/data");
	} else if (argc >= 3 && !strcmp(argv[1], "ls")) {
		DIR *d = opendir(argv[2]);
		struct dirent *e;
		char path[320];
		struct stat st;
		if (!d)
			return fail("ls");
		while ((e = readdir(d))) {
			snprintf(path, sizeof(path), "%s/%s", argv[2], e->d_name);
			if (stat(path, &st) == 0)
				printf("fs: ls %s %lu\n", e->d_name, (unsigned long)st.st_size);
		}
		closedir(d);
		printf("fs: ls done\n");
	} else if (argc >= 2 && !strcmp(argv[1], "tree")) {
		unsigned files = 0;
		unsigned long bytes = 0;
		if (fs_tree(argc >= 3 ? argv[2] : "/data", &files, &bytes) < 0)
			return fail("tree");
		printf("fs: tree done files %u bytes %lu\n", files, bytes);
	} else if (argc >= 3 && !strcmp(argv[1], "stress")) {
		unsigned files = strtoul(argv[2], NULL, 0);
		return files && files <= STRESS_MAX ? stress(files) : fail("stress");
	} else if (argc >= 4 && !strcmp(argv[1], "rate")) {
		unsigned seconds = strtoul(argv[2], NULL, 0), files = strtoul(argv[3], NULL, 0);
		return seconds >= 5 && files && files <= STRESS_MAX ? rate(seconds, files) : fail("rate");
	} else if (argc >= 3 && !strcmp(argv[1], "verify")) {
		long max;
		unsigned files = strtoul(argv[2], NULL, 0);
		return files && files <= STRESS_MAX ? stress_verify(files, 0, &max) : fail("verify");
	} else {
		printf("fs: FAIL usage %d\n", EINVAL);
		return -1;
	}
	return 0;
}

/* The Files app's jobs and D111's installs (D127): below the UI and powerd. */
#define FS_PRIORITY 80

int fs_cmd(int argc, char *argv[]) {
	struct sched_param caller, run = {.sched_priority = FS_PRIORITY};
	int policy;

	if (argc >= 4 && !strcmp(argv[1], "-p")) {
		run.sched_priority = (int)strtol(argv[2], NULL, 0);
		argv[2] = argv[0];
		argv += 2;
		argc -= 2;
	}
	int got = pthread_getschedparam(pthread_self(), &policy, &caller);
	int set = got == 0 ? pthread_setschedparam(pthread_self(), policy, &run) : got;
	int ret = fs_run(argc, argv);
	if (set == 0)
		pthread_setschedparam(pthread_self(), policy, &caller);
	return ret;
}

#ifndef FW89_RAMBOOT
static struct {
	volatile bool done;
	int packed;
} beside;

static void *beside_pack(void *arg) {
	uint32_t live;
	(void)arg;
	beside.packed = platform_volume_pack("/data", 2, &live);
	beside.done = true;
	return NULL;
}

static const char kept[] = FW89_VAR_TEST "/kept.bin", more[] = FW89_VAR_TEST "/more.bin",
                  gone[] = FW89_VAR_TEST "/gone.bin";

static int beside_failed(void) {
	int ret = fail("rww");
	unlink(kept);
	unlink(more);
	unlink(gone);
	return ret;
}

/*
 * "rww beside [HOLD_MS]": an open file is read over and over while two blocks with deleted records,
 * 9 MiB further on (3 where there is no room: SGOLD's partitions have 2) and so in another partition,
 * are reclaimed with their erases held HOLD_MS (2000) long. Its reads go on meanwhile, and right.
 * Opening it each time could wait: that reads the directory's record, which was written last, beside
 * the blocks.
 */
static int beside_cmd(uint32_t hold_ms) {
	enum { SIZE = 8192 };
	unsigned reads = 0, longest = 0;
	pthread_t thread;
	int bad = 0;

	uint32_t live, kept_at[8][2], pieces, tail_len;
	uint8_t tail[2048];
	safefile_mkdirs(FW89_VAR_TEST);
	/* So that the blocks with deleted records are those of the file that is gone. */
	platform_volume_pack("/data", UINT32_MAX, &live);
	struct statfs room;
	if (statfs("/data", &room) < 0)
		return beside_failed();
	unsigned far = (uint64_t)room.f_bavail * room.f_bsize >= 12u << 20 ? 9u << 20 : 3u << 20;
	if (write_file(kept, NULL, 0, SIZE, 1) < 0 || write_file(more, NULL, 0, far, 2) < 0 ||
	        write_file(gone, NULL, 0, 1u << 20, 3) < 0 || unlink(gone) < 0)
		return beside_failed();
	int fd = open(kept, O_RDONLY);
	if (fd < 0 || platform_volume_extents(fd, kept_at, 8, &pieces, tail, sizeof(tail), &tail_len) < 0) {
		if (fd >= 0)
			close(fd);
		return beside_failed();
	}
	beside.done = false;
	flashmap_reset_stats();
	flashmap_set_min_erase(hold_ms * 1000u);
	bool started = !pthread_create(&thread, NULL, beside_pack, NULL);
	while (started && !beside.done) {
		struct flashmap_stats t0, t1;
		flashmap_get_stats(&t0);
		bad |= compare_open(fd, 0, SIZE, 1);
		flashmap_get_stats(&t1);
		if (t1.now_us - t0.now_us > longest)
			longest = (unsigned)(t1.now_us - t0.now_us);
		reads++;
		usleep(5000);
	}
	if (started)
		pthread_join(thread, NULL);
	flashmap_set_min_erase(0);
	struct flashmap_stats where;
	flashmap_get_stats(&where);
	close(fd);
	unlink(kept);
	unlink(more);
	bool ok = started && !bad && beside.packed > 0 && reads >= 20u * beside.packed;
	printf("rww: beside %d erases of %lu ms at 0x%08lx-0x%08lx, the file at 0x%08lx: %u reads, "
	       "longest %u us, %s %s\n", beside.packed, (unsigned long)hold_ms, (unsigned long)where.lo,
	        (unsigned long)where.hi, (unsigned long)flashmap_data_address(kept_at[0][0]), reads,
	        longest, bad ? "wrong" : "right", ok ? "OK" : "FAIL");
	return ok ? 0 : -1;
}

/* Exercise the same fast read as the MTD without the file system's per-volume lock. The
 * independent reader knows the bytes at one extent of a file on a fresh test disk. It
 * never uses the address for a write. Check both files through sieffs after the run. */
struct program_reader {
	volatile bool done;
	bool wrong;
	unsigned reads;
	uint32_t off;
	uint8_t expected[128];
};

static void *read_program(void *arg) {
	struct program_reader *reader = arg;
	uint8_t data[sizeof(reader->expected)];
	unsigned tries = 0;

	while (!reader->done) {
		if (flashmap_read_beside(reader->off, data, sizeof(data))) {
			reader->reads++;
			if (memcmp(data, reader->expected, sizeof(data))) {
				reader->wrong = true;
				break;
			}
		}
		/* Let lower priority jobs run too if the writer is blocked. */
		if (++tries % 256)
			sched_yield();
		else
			usleep(1000);
	}
	return NULL;
}

static int program_cmd(void) {
	enum { KEPT = 4096, SIZE = 32768 };
	struct flashmap_program_stats stats = {0};
	unsigned reads = 0, written = 0;
	bool bad = false;

	safefile_mkdirs(FW89_VAR_TEST);
	flashmap_reset_stats();
	/* Advance past the file's own block. If it was at a partition boundary, put the
	 * next file in the new partition. No artificial busy time or forced suspend. */
	for (unsigned i = 0; i < 2 && !stats.suspends && !bad; i++) {
		struct program_reader reader = {0};
		uint32_t pieces[16][2], count, tail;
		if (write_file(kept, NULL, 0, KEPT, 1) < 0)
			return beside_failed();
		int fd = open(kept, O_RDONLY);
		if (fd < 0)
			return beside_failed();
		int err = platform_volume_extents(fd, pieces, 16, &count, NULL, 0, &tail);
		close(fd);
		if (err || !count || pieces[0][1] < sizeof(reader.expected))
			return beside_failed();
		reader.off = pieces[0][0];
		uint32_t seed = seed_of(1);
		rng_fill(&seed, reader.expected, sizeof(reader.expected));
		pthread_t thread;
		if (pthread_create(&thread, NULL, read_program, &reader))
			return beside_failed();
		for (unsigned n = 0; n < 10 && !bad && !stats.suspends; n++) {
			bad = write_file(more, NULL, 0, SIZE, n + 2) < 0 ||
			        compare_file(more, 0, SIZE, n + 2);
			written += SIZE;
			flashmap_get_program_stats(&stats);
		}
		reader.done = true;
		pthread_join(thread, NULL);
		reads += reader.reads;
		bad |= reader.wrong || compare_file(kept, 0, KEPT, 1);
	}
	unlink(kept);
	unlink(more);
	bool ok = !bad && reads && stats.suspends && stats.yields && !stats.suspend_failed;
	printf("rww: program %u bytes, %lu commands, %lu yields, %u reads, %lu other, "
	       "%lu suspends, longest %lu us, %s %s\n", written, (unsigned long)stats.commands,
	       (unsigned long)stats.yields, reads, (unsigned long)stats.parallel,
	       (unsigned long)stats.suspends, (unsigned long)stats.longest_us,
	       bad ? "wrong" : stats.suspend_failed ? "timeout" : "right", ok ? "OK" : "FAIL");
	return ok ? 0 : -1;
}

/*
 * GPTU0 delivers the OS ticks due at each interrupt. Starting just before delivery can count
 * an overdue tick as well as a partial tick in the window. Start on a fresh tick instead.
 * Bound the wait with STM so a stopped tick fails the test before we force any busy time.
 */
static int rww_start(struct flashmap_stats *stats, clock_t *tick, long hz) {
	struct tms tms;
	clock_t first = times(&tms);
	flashmap_get_stats(stats);
	uint64_t start = stats->now_us;
	do {
		sched_yield();
		*tick = times(&tms);
		flashmap_get_stats(stats);
		if (*tick != first)
			return 0;
	} while ((stats->now_us - start) * hz < 2000000u);
	errno = ETIMEDOUT;
	return -1;
}

/*
 * Rewrites a 16 KiB file in /data for SECONDS while every program and erase holds its data
 * partition in status mode for at least HOLD_US (default 15 ms) with IRQ enabled. Meanwhile the
 * system tick interrupts; its handler and everything it calls run from flash, from the fw
 * partitions. With HOLD_US longer than a tick period every one of the ops busy windows contains
 * at least one tick. The proof passes when nothing faulted, at least one op ran, and the ticks
 * counted match the time passed (STM) within one tick.
 */
int rww_cmd(int argc, char *argv[]) {
	if (argc > 1 && !strcmp(argv[1], "program"))
		return program_cmd();
	if (argc > 1 && !strcmp(argv[1], "beside"))
		return beside_cmd(argc > 2 ? strtoul(argv[2], NULL, 0) : 2000);
	unsigned seconds = argc > 1 ? strtoul(argv[1], NULL, 0) : 5;
	uint32_t hold = argc > 2 ? strtoul(argv[2], NULL, 0) : 15000;
	long hz = sysconf(_SC_CLK_TCK);
	struct flashmap_stats s0, s1;
	struct tms tms;
	clock_t t0;
	uint32_t seed = 1;

	safefile_mkdirs(FW89_VAR_TEST);
	flashmap_reset_stats();
	if (hz <= 0 || rww_start(&s0, &t0, hz) < 0)
		return fail("rww tick");
	flashmap_set_min_busy(hold);
	do {
		if (write_file(FW89_VAR_TEST "/rww.bin", NULL, 0, 16384, seed++) < 0) {
			flashmap_set_min_busy(0);
			return fail("rww");
		}
		flashmap_get_stats(&s1);
	} while (s1.now_us - s0.now_us < (uint64_t)seconds * 1000000u);
	clock_t t1 = times(&tms);
	flashmap_get_stats(&s1);
	flashmap_set_min_busy(0);
	unlink(FW89_VAR_TEST "/rww.bin");

	uint64_t elapsed = s1.now_us - s0.now_us;
	unsigned long ops = s1.ops - s0.ops;
	long ticks = (long)(t1 - t0);
	long expected = (long)(elapsed * (uint64_t)hz / 1000000u);
	int ok = ops > 0 && (uint64_t)hold * hz > 1000000u && labs(ticks - expected) <= 1;
	printf("rww: ops %lu at 0x%08lx-0x%08lx hold %lu tick %ld busy %llu of %llu ticks %ld "
	       "expected %ld %s\n",
	        ops, (unsigned long)s1.lo, (unsigned long)s1.hi, (unsigned long)hold, 1000000L / hz,
	        (unsigned long long)(s1.busy_us - s0.busy_us), (unsigned long long)elapsed, ticks,
	        expected, ok ? "OK" : "FAIL");
	return ok ? 0 : -1;
}
#endif

/*
 * The write-refusal test (platform/flashmap.h, flashmap_refusals): the NOR driver refuses to
 * program outside the writable flash. "flash-refuse: 0x<addr>+<len> <err>" for each address
 * tried, then "flash-refuse: OK <n>" when every one was refused, or "flash-refuse: FAIL ...".
 */
int flash_refuse_cmd(int argc, char *argv[]) {
	struct flashmap_refusal r[32];
	unsigned bad = 0;

	(void)argc;
	(void)argv;
	unsigned n = flashmap_refusals(r, sizeof(r) / sizeof(r[0]));
	for (unsigned i = 0; i < n; i++) {
		printf("flash-refuse: 0x%08lx+%lu %d\n", (unsigned long)r[i].addr,
		        (unsigned long)r[i].len, r[i].err);
		bad += r[i].err != FLASHMAP_ERR_REFUSED;
	}
	if (!n || bad) {
		printf("flash-refuse: FAIL %u of %u not refused\n", bad, n);
		return -1;
	}
	printf("flash-refuse: OK %u\n", n);
	return 0;
}
