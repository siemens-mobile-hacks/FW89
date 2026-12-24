/* SPDX-License-Identifier: MIT */
/*
 * The apps store on the phone (fw89/system/store.h, D111): lib/appstore over the board's apps
 * area (platform/apps_area.h), linked against the firmware's exports, with the data and hot
 * windows mapped by platform/memprot.h. Also the provider of /app (platform/appfs.h) and of the
 * installed programs that program.c runs by path (/app/bin/<name>).
 *
 * The store mounts at the first call (fw89_store_start at the UI's start): a core whose exports
 * moved (core_id) relinks every module then, before anything runs.
 *
 * Writing the apps area busies a read-while-write partition, and a write may move any record:
 * nothing installed may run from it meanwhile, so the store writes only while no installed module
 * is open. A job closes every installed app and program that runs first (D111, owner 2026-12-19).
 *
 * The UI installs and uninstalls as jobs (fw89_store_job_start): a thread at JOB_PRIORITY, below
 * the UI, powerd and every thread that writes /data, does the work while the store's other calls answer "busy" at once. On the
 * phone a job takes seconds (an erase is about 1 s, a full write buffer about 2 ms, polled), and
 * done in the UI thread it starved powerd at the same priority until the watchdog switched the
 * phone off (D111).
 *
 * Console lines:
 *   store: <n> modules, <free> of <total> KiB free
 *   store: no apps area
 *   store: mount failed: <why>
 *   store: <name> installed|uninstalled|... (the line for the user)
 *   store: step read|check|room|link|write|finish|remove <ms> ms, <n> erases, <k> KiB programmed
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/program.h>
#include <fw89/timer.h>
#include <fw89/system/store.h>
#include <fw89/version.h>

#include "module.h"
#include "sdk_port.h"

/* fw89_store_run's job (below): its screen, NULL once the user closed the dialog or its app went. */
static struct {
	fw89_screen *s;
	fw89_timer *poll;
	unsigned shown;
	void (*done)(fw89_screen *s, int ret, const char *why);
} g_run;

#ifdef __NuttX__
#include <malloc.h>

#include <platform/appfs.h>
#include <platform/apps_area.h>
#include <platform/cpu.h>
#include <platform/memprot.h>

#include <fw89/audio.h>
#include <fw89/java.h>

#include "appstore/appstore.h"
#include "audiod/decoder.h"
#include "bus/bus.h"
#include "mediad/msg.h"
#include "java/java.h"
#include "exports.h"
#include "video/video.h"

/* For the user: an installed app's own title (fw89_app_at), else NAME. UI thread. */
static const char *shown_name(const char *name) {
	const struct fw89_app_def *def;
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && def->name && !strcmp(def->id, name))
			return fw89_tr(def->name);
	return name;
}

/* NAMES (N of them, each SIZE bytes apart) as "A, B, C" in OUT, each as shown_name has it if
 * SHOWN. UI thread. */
static void name_list(const char *names, unsigned n, size_t size, bool shown, char *out, size_t len) {
	size_t o = 0;
	if (len)
		out[0] = 0;
	for (unsigned i = 0; i < n && o + 1 < len; i++) {
		const char *name = names + i * size;
		int w = snprintf(out + o, len - o, "%s%s", i ? ", " : "", shown ? shown_name(name) : name);
		o += w > 0 ? (size_t)w : 0;
	}
}

#define WINDOW_HALF ((MEMPROT_WINDOW_END - MEMPROT_WINDOW_START) / 2)
#define MAPS        32
#define PKG_MAX     (8u << 20)
#define PKG_MEMBER_MAX 95 /* bytes of a name in a .pkg89, as fw89pkg.py has it */

/* Recursive by hand: the NuttX configuration has no mutex types. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_owner;
static unsigned g_depth;
static struct appstore g_s;
static bool g_tried, g_ok;
static char g_core_version[16];
static struct elfload_abi g_abi[64];
static struct {
	uint32_t va, size;
	void *mem;
} g_maps[MAPS];

static void lock(void) {
	if (g_depth && pthread_equal(g_owner, pthread_self())) {
		g_depth++;
		return;
	}
	pthread_mutex_lock(&g_lock);
	g_owner = pthread_self();
	g_depth = 1;
}

static void pins_open(void);
static bool mounted(void);
static bool g_pins_down; /* closed for a write: opened again as the store is left */

static void unlock(void) {
	if (g_depth == 1 && g_pins_down) {
		g_pins_down = false;
		pins_open();
	}
	if (--g_depth == 0)
		pthread_mutex_unlock(&g_lock);
}

static atomic_bool g_job_running;

/* lock(), unless a job keeps the store for another thread: false then, at once. */
static bool enter(void) {
	if (g_depth && pthread_equal(g_owner, pthread_self())) {
		g_depth++;
		return true;
	}
	while (pthread_mutex_trylock(&g_lock) != 0) {
		if (atomic_load(&g_job_running))
			return false;
		usleep(1000);
	}
	g_owner = pthread_self();
	g_depth = 1;
	return true;
}

static uint32_t up(uint32_t v, uint32_t a) {
	return (v + a - 1) & ~(a - 1);
}

/* --- What the store needs ---------------------------------------------------------------------- */

static const uint8_t *flash_map(void *ctx, uint32_t addr) {
	(void)ctx;
	return (const uint8_t *)(uintptr_t)addr;
}

/* Below the log writer (60) and powerd's (80), above the Java VM (50) and programs (40). A flash
 * program is polled and NuttX has no priority inheritance here: at 80 the job kept the log writer
 * from running while that held /data's lock, and the UI, waiting for the lock, missed its heartbeat
 * (D143). */
#define JOB_PRIORITY 55
/* The lower threads get a tick this often, so that one holding a lock can let it go. */
#define JOB_REST_US  100000u

static uint64_t g_flash_us; /* in erases and programs, for store_mount_times */

static int flash_program(void *ctx, uint32_t addr, const void *src, size_t len) {
	static uint64_t rested;
	(void)ctx;
	uint64_t t0 = cpu_time_us();
	if (t0 - rested >= JOB_REST_US) {
		usleep(1);
		rested = t0 = cpu_time_us();
	}
	int ret = apps_area_program(addr, src, len);
	g_flash_us += cpu_time_us() - t0;
	return ret;
}

static int flash_erase(void *ctx, uint32_t addr) {
	(void)ctx;
	uint64_t t0 = cpu_time_us();
	int ret = apps_area_erase(addr);
	g_flash_us += cpu_time_us() - t0;
	return ret;
}

static int resolve_core(void *ctx, const char *name, int kind, struct elfload_symbol *out) {
	(void)ctx;
	return module_resolve_core(name, (kind & ~APPSTORE_FIRMWARE) == FW89_MODULE_CONSOLE,
	        kind & APPSTORE_FIRMWARE, out);
}

/* Changes whenever an export, or a console program's stand-in for one, moves. */
static uint32_t g_core_salt; /* store_relink_test's stand-in for a new image */

static uint32_t core_id(void) {
	uint32_t h = 2166136261u ^ g_core_salt;
	for (unsigned i = 0; i < fw89_exports_count; i++) {
		struct elfload_symbol sym;
		uint32_t v[2] = {0, 0};
		if (!module_resolve_core(fw89_exports[i].name, true, false, &sym))
			v[0] = sym.addr;
		v[1] = (uint32_t)(uintptr_t)fw89_exports[i].addr;
		for (const char *p = fw89_exports[i].name; *p; p++)
			h = (h ^ (uint8_t)*p) * 16777619u;
		for (unsigned k = 0; k < sizeof(v); k++)
			h = (h ^ ((const uint8_t *)v)[k]) * 16777619u;
	}
	for (unsigned i = 0; i < fw89_fw_exports_count; i++) {
		struct elfload_symbol sym = {0};
		module_resolve_core(fw89_fw_exports[i].name, false, true, &sym);
		uint32_t v[2] = {sym.addr, sym.addr};
		for (const char *p = fw89_fw_exports[i].name; *p; p++)
			h = (h ^ (uint8_t)*p) * 16777619u;
		for (unsigned k = 0; k < sizeof(v); k++)
			h = (h ^ ((const uint8_t *)v)[k]) * 16777619u;
	}
	return h ? h : 1;
}

/* --- An install's steps and progress ------------------------------------------------------------
 *
 * The bar shows time: the time spent over that plus the time estimated for the rest. A step's
 * estimate comes from what it works on (the file's size, the area's, the chip's typical erase
 * and buffer times from its CFI table). A step that counts its work (bytes read, erases, bytes
 * programmed) is extrapolated from its own rate once it has begun; the CPU's steps are scaled by
 * how long the check took against its estimate. */

enum { ST_READ, ST_CHECK, ST_ROOM, ST_LINK, ST_WRITE, ST_FINISH, ST_REMOVE, ST_COUNT };
static const char *const g_step_names[ST_COUNT] = {
        "read", "check", "room", "link", "write", "finish", "remove"};
static const char *const g_step_keys[ST_COUNT] = {"store.step_check", "store.step_check",
        "store.step_room", "store.step_write", "store.step_write", "store.step_finish",
        "store.step_remove"};

/* The phone's speeds where no chip table says (the EL71's, D111): the card through vfat, and the
 * CPU's link, area scan and CRC per MiB, about six times the emulator's (whose CPU runs faster
 * than the phone's while its flash takes the chip's time). */
#define READ_MS_PER_MIB   1000u
#define CHECK_MS_PER_MIB  2500u
#define SCAN_MS_PER_MIB   300u
#define FINISH_MS_PER_MIB 600u
#define REMOVE_MS         1000u

static struct {
	atomic_int step; /* ST_*, -1: none */
	atomic_uint start_ms, step_ms[ST_COUNT];
	atomic_uint file, read; /* bytes */
	atomic_uint erased, erases, programmed, bytes;
	atomic_uint all, before; /* a .pkg89 of packages: their bytes, and those of the ones done */
	uint32_t area, erase_ms, buffer_us, buffer; /* set when the job starts */
	uint32_t step_erased, step_programmed;     /* for the console line */
} g_pr = {.step = -1};

static atomic_uint g_job_file; /* the installed file's size */

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static void progress(void *ctx, const struct appstore_work *w) {
	(void)ctx;
	atomic_store(&g_pr.erased, w->erased);
	atomic_store(&g_pr.erases, w->erases);
	atomic_store(&g_pr.programmed, w->programmed);
	atomic_store(&g_pr.bytes, w->bytes);
}

/* The next step, -1 at the end: the console line for the one before. */
static void step_to(int st) {
	uint32_t now = now_ms(), erased = atomic_load(&g_pr.erased);
	uint32_t programmed = atomic_load(&g_pr.programmed);
	int was = atomic_load(&g_pr.step);
	if (was >= 0)
		syslog(LOG_INFO, "store: step %s %lu ms, %lu erases, %lu KiB programmed\n",
		        g_step_names[was], (unsigned long)(now - atomic_load(&g_pr.step_ms[was])),
		        (unsigned long)(erased - g_pr.step_erased),
		        (unsigned long)((programmed - g_pr.step_programmed) / 1024));
	g_pr.step_erased = erased;
	g_pr.step_programmed = programmed;
	if (st >= 0)
		atomic_store(&g_pr.step_ms[st], now);
	atomic_store(&g_pr.step, st);
}

static void lib_step(void *ctx, int st) {
	(void)ctx;
	step_to(ST_CHECK + st);
}

/* The counts from here on are for FILE bytes: the job's file, or the next package in it. */
static void progress_part(uint32_t file) {
	memset(&g_s.work, 0, sizeof(g_s.work));
	atomic_store(&g_pr.erased, 0);
	atomic_store(&g_pr.erases, 0);
	atomic_store(&g_pr.programmed, 0);
	atomic_store(&g_pr.bytes, 0);
	atomic_store(&g_pr.read, 0);
	atomic_store(&g_pr.file, file);
	atomic_store(&g_pr.start_ms, now_ms());
	g_pr.step_erased = g_pr.step_programmed = 0;
}

static void progress_start(uint32_t file) {
	atomic_store(&g_job_file, file);
	atomic_store(&g_pr.all, 0);
	atomic_store(&g_pr.before, 0);
	progress_part(file);
	g_pr.area = 0;
	for (unsigned k = 0; k < g_s.f.nspans; k++)
		g_pr.area += g_s.f.span[k].size;
	if (apps_area_times(&g_pr.erase_ms, &g_pr.buffer_us, &g_pr.buffer) || !g_pr.buffer) {
		g_pr.erase_ms = 1024;
		g_pr.buffer_us = 2048;
		g_pr.buffer = 1024;
	}
}

static uint32_t per_mib(uint32_t bytes, uint32_t ms) {
	return (uint32_t)((uint64_t)bytes * ms >> 20);
}

/* Step ST's estimate in ms, the CPU's scaled by K/1024. */
static uint32_t estimate(int st, uint32_t k) {
	uint32_t file = atomic_load(&g_pr.file), bytes = atomic_load(&g_pr.bytes);
	switch (st) {
		case ST_READ:
			return per_mib(file, READ_MS_PER_MIB);
		case ST_CHECK:
			return (uint32_t)((uint64_t)per_mib(file, CHECK_MS_PER_MIB) * k >> 10);
		case ST_LINK: /* measured: twice the check (the link again, the record built) */
			return (uint32_t)((uint64_t)per_mib(file, 2 * CHECK_MS_PER_MIB) * k >> 10);
		case ST_ROOM:
			return (uint32_t)((uint64_t)per_mib(g_pr.area, SCAN_MS_PER_MIB) * k >> 10) +
			       atomic_load(&g_pr.erases) * g_pr.erase_ms;
		case ST_WRITE:
			/* Before the room is found, about the file's size. */
			return (uint32_t)((uint64_t)(bytes ? bytes : file) * g_pr.buffer_us / g_pr.buffer / 1000u);
		case ST_FINISH:
			return (uint32_t)((uint64_t)per_mib(file, FINISH_MS_PER_MIB) * k >> 10);
		case ST_REMOVE:
			return REMOVE_MS;
	}
	return 0;
}

static unsigned part_percent(int *step) {
	int st = atomic_load(&g_pr.step);
	*step = st;
	if (st < 0)
		return 0;
	uint32_t now = now_ms(), k = 1024;
	uint32_t check_est = per_mib(atomic_load(&g_pr.file), CHECK_MS_PER_MIB);
	if (st > ST_CHECK && st != ST_REMOVE && check_est) {
		uint32_t took = atomic_load(&g_pr.step_ms[ST_CHECK + 1]) - atomic_load(&g_pr.step_ms[ST_CHECK]);
		k = (uint32_t)((uint64_t)took * 1024 / check_est);
		k = k < 200 ? 200 : k > 10240 ? 10240 : k;
	}
	uint32_t in_step = now - atomic_load(&g_pr.step_ms[st]), est = estimate(st, k);
	uint32_t done = 0, total = 0;
	switch (st) {
		case ST_READ:
			done = atomic_load(&g_pr.read), total = atomic_load(&g_pr.file);
			break;
		case ST_ROOM:
			done = atomic_load(&g_pr.erased), total = atomic_load(&g_pr.erases);
			break;
		case ST_WRITE:
			done = atomic_load(&g_pr.programmed), total = atomic_load(&g_pr.bytes);
			break;
	}
	uint64_t rest;
	if (total && done * 50u >= total) /* 2 % counted: its own rate */
		rest = (uint64_t)in_step * (total - done) / done;
	else if (in_step < est)
		rest = est - in_step;
	else
		rest = est / 8 + 100; /* late: creep on */
	for (int s = st + 1; s <= ST_FINISH && st != ST_REMOVE; s++)
		rest += estimate(s, k);
	uint64_t spent = now - atomic_load(&g_pr.start_ms);
	unsigned pct = spent + rest ? (unsigned)(spent * 100 / (spent + rest)) : 0;
	return pct > 99 ? 99 : pct;
}

/* How far the job is, 0-99, and its step (ST_*, -1 none). */
static unsigned job_percent(int *step) {
	unsigned pct = part_percent(step);
	uint32_t all = atomic_load(&g_pr.all);
	if (!all)
		return pct;
	uint64_t done = (uint64_t)atomic_load(&g_pr.before) * 100 +
	                (uint64_t)atomic_load(&g_pr.file) * pct;
	pct = (unsigned)(done / all);
	return pct > 99 ? 99 : pct;
}

/* The file, read in pieces for the progress. */
static uint8_t *read_file(const char *path, size_t max, size_t *len, int *err) {
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		*err = -errno;
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	if (st.st_size <= 0 || (uint64_t)st.st_size > max) {
		close(fd);
		*err = -ENOEXEC;
		return NULL;
	}
	progress_start((uint32_t)st.st_size);
	step_to(ST_READ);
	uint8_t *buf = malloc((size_t)st.st_size);
	size_t got = 0;
	*err = buf ? 0 : -ENOMEM;
	while (buf && got < (size_t)st.st_size) {
		size_t n = (size_t)st.st_size - got;
		ssize_t r = read(fd, buf + got, n > 32768 ? 32768 : n);
		if (r <= 0) {
			*err = r < 0 ? -errno : -EIO;
			free(buf);
			buf = NULL;
			break;
		}
		got += (size_t)r;
		atomic_store(&g_pr.read, (uint32_t)got);
	}
	close(fd);
	*len = got;
	return buf;
}

static bool in_use(void *ctx, const struct appstore_module *m) {
	(void)ctx;
	return m->opened > 0;
}

static int remember(uint32_t va, uint32_t size, void *mem) {
	for (unsigned i = 0; i < MAPS; i++)
		if (!g_maps[i].size) {
			g_maps[i].va = va;
			g_maps[i].size = size;
			g_maps[i].mem = mem;
			return 0;
		}
	return -ENOMEM;
}

static struct store_open_times g_times;

static int map_data_timed(uint32_t va, uint32_t size, const void *init, uint32_t init_len);

static int map_data(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	(void)ctx;
	uint64_t t0 = cpu_time_us();
	int ret = map_data_timed(va, size, init, init_len);
	g_times.data_us += (uint32_t)(cpu_time_us() - t0);
	g_times.data_bytes += size;
	return ret;
}

static int map_data_timed(uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	size = up(size, MEMPROT_PAGE);
	uint8_t *mem = memalign(MEMPROT_PAGE, size);
	if (!mem)
		return -ENOMEM;
	memcpy(mem, init, init_len);
	memset(mem + init_len, 0, size - init_len);
	int ret = remember(va, size, mem);
	if (!ret)
		ret = memprot_map(va, (uint32_t)(uintptr_t)mem, size, MEMPROT_RW);
	if (ret) {
		for (unsigned i = 0; i < MAPS; i++)
			if (g_maps[i].mem == mem)
				g_maps[i].size = 0;
		free(mem);
	}
	return ret;
}

/* Hot code is copied to RAM while the module is open; without the memory it runs from flash. */
static int map_hot_timed(uint32_t va, uint32_t flash, uint32_t size);

static int map_hot(void *ctx, uint32_t va, uint32_t flash, uint32_t size) {
	(void)ctx;
	uint64_t t0 = cpu_time_us();
	int ret = map_hot_timed(va, flash, size);
	g_times.hot_us += (uint32_t)(cpu_time_us() - t0);
	g_times.hot_bytes += size;
	return ret;
}

static int map_hot_timed(uint32_t va, uint32_t flash, uint32_t size) {
	size = up(size, MEMPROT_PAGE);
	uint8_t *mem = memalign(MEMPROT_PAGE, size);
	if (mem)
		memcpy(mem, (const void *)(uintptr_t)flash, size);
	int ret = remember(va, size, mem);
	if (!ret)
		ret = memprot_map(va, mem ? (uint32_t)(uintptr_t)mem : flash, size, MEMPROT_RO);
	if (ret) {
		for (unsigned i = 0; i < MAPS; i++)
			if (g_maps[i].va == va && g_maps[i].size == size)
				g_maps[i].size = 0;
		free(mem);
	}
	return ret;
}

static void unmap(void *ctx, uint32_t va, uint32_t size) {
	(void)ctx;
	memprot_unmap(va, up(size, MEMPROT_PAGE));
	for (unsigned i = 0; i < MAPS; i++)
		if (g_maps[i].size && g_maps[i].va == va) {
			free(g_maps[i].mem);
			g_maps[i].size = 0;
			break;
		}
}

/* --- /app -------------------------------------------------------------------------------------- */

static bool listed_in(const struct appstore_module *m, const char *dir) {
	if (!strcmp(dir, "bin"))
		return m->kind == FW89_MODULE_CONSOLE || m->kind == FW89_MODULE_UI;
	if (!strcmp(dir, "lib"))
		return m->kind == FW89_MODULE_LIBRARY;
	if (!strcmp(dir, "share"))
		return m->kind == FW89_STORE_FILES;
	return false;
}

/* A file /app makes when it is read: a module's .elf or .so (appstore_elf_open) or a package's
 * .pkg89. */
struct made {
	bool pkg;
	uint32_t size;
	union {
		struct appstore_elf e;
		struct appstore_pkg p;
	} u;
};

static bool ends_with(const char *name, const char *ext) {
	size_t n = strlen(name), e = strlen(ext);
	return n > e && !strcmp(name + n - e, ext);
}

static bool is_module_file(const char *name) {
	return ends_with(name, ".elf") || ends_with(name, ".so");
}

static struct made g_made; /* for the sizes /app lists, the store held */

static int made_open(const struct appstore_module *m, const char *bundle, struct made *d) {
	d->pkg = !m;
	int ret = m ? appstore_elf_open(&g_s, m, &d->u.e) : appstore_pkg_open(&g_s, bundle, &d->u.p);
	d->size = ret ? 0 : d->pkg ? d->u.p.size : d->u.e.size;
	return ret;
}

/* Up to the extension of NAME ("music.elf", "codecs.so", "video.pkg89"): NAME itself when it has
 * none of them. */
static const char *bare_name(const char *name, char *buf, size_t len) {
	const char *dot = strrchr(name, '.');
	if (!dot || !(is_module_file(name) || ends_with(name, ".pkg89")) || (size_t)(dot - name) >= len)
		return name;
	memcpy(buf, name, (size_t)(dot - name));
	buf[dot - name] = 0;
	return buf;
}

/* What the file at PATH ("bin/music.elf", "packages/video.pkg89") is made from: a module
 * (*M) or a package (*M NULL, its name in BUNDLE). */
static bool made_from(const char *path, const struct appstore_module **m, char *bundle) {
	const char *slash = strchr(path, '/'), *dot = strrchr(path, '.');
	if (!slash || !dot || dot < slash || strchr(slash + 1, '/') ||
	        (size_t)(dot - slash - 1) > APPSTORE_NAME_MAX)
		return false;
	memcpy(bundle, slash + 1, (size_t)(dot - slash - 1));
	bundle[dot - slash - 1] = 0;
	*m = NULL;
	if (!strncmp(path, "packages/", 9) && !strcmp(dot, ".pkg89")) {
		for (unsigned i = 0; i < g_s.n; i++)
			if (g_s.live[i] && !strcmp(g_s.rec[i].bundle, bundle))
				return true;
		return false;
	}
	char dir[4];
	if (slash - path != 3)
		return false;
	memcpy(dir, path, 3);
	dir[3] = 0;
	if (strcmp(dot, strcmp(dir, "lib") ? ".elf" : ".so"))
		return false;
	*m = appstore_find(&g_s, bundle);
	return *m && listed_in(*m, dir);
}

static int fs_list(const char *dir, unsigned index, struct appfs_entry *out) {
	if (!g_ok)
		return -ENOENT;
	memset(out, 0, sizeof(*out));
	if (!strncmp(dir, "share/", 6)) {
		const struct appstore_module *m = NULL;
		for (unsigned i = 0; i < appstore_count(&g_s) && !m; i++) {
			const struct appstore_module *r = appstore_at(&g_s, i);
			if (r->kind == FW89_STORE_FILES && !strcmp(r->name, dir + 6))
				m = r;
		}
		const uint8_t *bytes;
		uint32_t len;
		const char *name = m ? appstore_resource_at(&g_s, m, index, &bytes, &len) : NULL;
		if (!name)
			return -ENOENT;
		snprintf(out->name, sizeof(out->name), "%s", name);
		out->size = len;
		out->data = bytes;
		return 0;
	}
	if (!strcmp(dir, "packages")) {
		const char *bundle = appstore_package_at(&g_s, index);
		if (!bundle)
			return -ENOENT;
		snprintf(out->name, sizeof(out->name), "%s.pkg89", bundle);
		out->size = made_open(NULL, bundle, &g_made) ? 0 : g_made.size;
		return 0;
	}
	unsigned k = 0;
	for (unsigned i = 0; i < appstore_count(&g_s); i++) {
		const struct appstore_module *m = appstore_at(&g_s, i);
		if (!listed_in(m, dir) || k++ != index)
			continue;
		out->dir = m->kind == FW89_STORE_FILES;
		if (out->dir) {
			snprintf(out->name, sizeof(out->name), "%s", m->name);
		} else {
			snprintf(out->name, sizeof(out->name), "%s%s", m->name, appstore_extension(m->kind));
			out->size = made_open(m, NULL, &g_made) ? 0 : g_made.size;
		}
		return 0;
	}
	return -ENOENT;
}

static int fs_lookup(const char *path, struct appfs_entry *out) {
	if (!g_ok)
		return -ENOENT;
	memset(out, 0, sizeof(*out));
	if (!strncmp(path, "share/", 6)) {
		char bundle[APPSTORE_NAME_MAX + 1];
		const char *slash = strchr(path + 6, '/');
		if (!slash || (size_t)(slash - path - 6) >= sizeof(bundle))
			return -ENOENT;
		memcpy(bundle, path + 6, (size_t)(slash - path - 6));
		bundle[slash - path - 6] = 0;
		uint32_t len;
		const uint8_t *bytes = appstore_resource(&g_s, bundle, slash + 1, &len);
		if (!bytes)
			return -ENOENT;
		snprintf(out->name, sizeof(out->name), "%s", slash + 1);
		out->size = len;
		out->data = bytes;
		return 0;
	}
	const struct appstore_module *m;
	char bundle[APPSTORE_NAME_MAX + 1];
	if (!made_from(path, &m, bundle))
		return -ENOENT;
	snprintf(out->name, sizeof(out->name), "%s", strrchr(path, '/') + 1);
	out->size = made_open(m, bundle, &g_made) ? 0 : g_made.size;
	return 0;
}

/* A made file's bytes (platform/appfs.h): the store is held for one piece at a time, and the
 * file is made again (it must come out the same size) when its records have moved meanwhile. A
 * .pkg89's CRCs are summed first, a part at a time. */
static int fs_read(const char *path, void **state, uint32_t off, void *buf, uint32_t len) {
	struct made *d = *state;
	if (!d && !(d = *state = calloc(1, sizeof(*d))))
		return -ENOMEM;
	for (;;) {
		if (!enter())
			return -EBUSY;
		const struct appstore_module *m;
		char bundle[APPSTORE_NAME_MAX + 1];
		if (!g_ok || !made_from(path, &m, bundle) || (d->size && d->pkg != !m)) {
			unlock();
			return -EIO;
		}
		bool pkg = !m;
		if (!d->size || !(pkg ? appstore_pkg_check(&g_s, &d->u.p)
		                      : appstore_elf_check(&g_s, &d->u.e, m->name))) {
			uint32_t was = d->size;
			int ret = made_open(m, bundle, d);
			if (ret || (was && d->size != was)) {
				d->size = 0;
				unlock();
				return -EIO;
			}
		}
		int more = pkg ? appstore_pkg_sum(&g_s, &d->u.p, 32 * 1024) : 0;
		if (more > 0) {
			unlock();
			continue;
		}
		uint32_t n = more < 0 ? 0
		           : pkg      ? appstore_pkg_read(&g_s, &d->u.p, off, buf, len < 16384 ? len : 16384)
		                      : appstore_elf_read(&g_s, &d->u.e, off, buf, len < 16384 ? len : 16384);
		unlock();
		return more < 0 ? -EIO : (int)n;
	}
}

static void fs_release(void *state) {
	free(state);
}

static void fs_space(uint32_t *total, uint32_t *avail) {
	*total = *avail = 0;
	if (enter()) {
		if (g_ok)
			appstore_space(&g_s, avail, total);
		unlock();
	}
}

static bool fs_hold(bool on) {
	if (on)
		return enter();
	unlock();
	return true;
}

static const struct appfs_ops g_fs = {fs_list, fs_lookup, fs_hold, fs_read, fs_release, fs_space};

/* --- Mount ------------------------------------------------------------------------------------- */

static struct store_mount_times g_mount;
static bool g_defer_relink; /* fw89_store_start: the relink is a job, with its progress shown */
static atomic_uint g_relink_done, g_relink_total, g_relink_bytes;

static void relinking(void *ctx, unsigned done, unsigned total) {
	(void)ctx;
	atomic_store(&g_relink_done, done);
	atomic_store(&g_relink_total, total);
}

static void mount_said(uint32_t t0) {
	g_mount = (struct store_mount_times){.ms = now_ms() - t0,
	        .flash_ms = (uint32_t)(g_flash_us / 1000),
	        .erases = g_s.work.erased,
	        .kib = g_s.work.programmed / 1024,
	        .modules = appstore_count(&g_s)};
	uint32_t free_bytes, total;
	appstore_space(&g_s, &free_bytes, &total);
	/* After a new image, the time is mostly the relink of every module. */
	syslog(LOG_INFO,
	        "store: %u modules, %lu of %lu KiB free, mounted in %lu ms (flash %lu ms, %lu erases, "
	        "%lu KiB programmed)\n",
	        appstore_count(&g_s), (unsigned long)(free_bytes / 1024),
	        (unsigned long)(total / 1024), (unsigned long)g_mount.ms,
	        (unsigned long)g_mount.flash_ms, (unsigned long)g_mount.erases,
	        (unsigned long)g_mount.kib);
}

/* The relink after a new image: g_s.work and g_flash_us count it. */
/* --- Pins (fw89_store_pin) -------------------------------------------------------------------- */

static struct {
	const struct fw89_store_pin *p;
	const struct appstore_module *m; /* open */
} g_pins[FW89_STORE_PINS];
static unsigned g_npins;

static unsigned pin_holds(const struct appstore_module *m) {
	unsigned n = 0;
	for (unsigned i = 0; i < g_npins; i++)
		n += g_pins[i].m == m;
	return n;
}

static void pins_open(void) {
	for (unsigned i = 0; i < g_npins; i++) {
		const struct fw89_store_pin *p = g_pins[i].p;
		const struct appstore_module *m = appstore_find(&g_s, p->library);
		if (g_pins[i].m || !m || m->kind != FW89_MODULE_LIBRARY || m->state != APPSTORE_READY ||
		        appstore_open(&g_s, m))
			continue;
		int ret = 0;
		for (unsigned k = 0; !ret && k < p->count; k++) {
			uint32_t addr;
			ret = appstore_export(&g_s, m, p->names[k], &addr);
			p->addrs[k] = (void *)(uintptr_t)addr;
		}
		if (ret) {
			syslog(LOG_WARNING, "store: %s exports not all of the pinned names\n", p->library);
			appstore_close(&g_s, m);
			continue;
		}
		g_pins[i].m = m;
		p->changed(true);
	}
}

/* Before a write: every pinned library closed until the store is left. */
static void pins_close(void) {
	for (unsigned i = 0; i < g_npins; i++)
		if (g_pins[i].m) {
			g_pins[i].p->changed(false);
			appstore_close(&g_s, g_pins[i].m);
			g_pins[i].m = NULL;
		}
	g_pins_down = true;
}

int fw89_store_pin(const struct fw89_store_pin *pin) {
	lock();
	int ret = g_npins < FW89_STORE_PINS ? 0 : -ENOSPC;
	if (!ret) {
		g_pins[g_npins++].p = pin;
		if (mounted())
			pins_open();
	}
	unlock();
	return ret;
}

static void relink_now(void) {
	pins_close();
	uint32_t t0 = now_ms(), bytes;
	memset(&g_s.work, 0, sizeof(g_s.work));
	g_flash_us = 0;
	atomic_store(&g_relink_total, appstore_stale(&g_s, &bytes));
	atomic_store(&g_relink_bytes, bytes);
	atomic_store(&g_relink_done, 0);
	atomic_store(&g_pr.programmed, 0);
	appstore_relink(&g_s);
	mount_said(t0);
}

static bool mounted(void) {
	if (g_tried)
		return g_ok;
	g_tried = true;
	struct apps_piece p[APPS_AREA_MAX_PIECES];
	unsigned n = apps_area_pieces(p, APPS_AREA_MAX_PIECES);
	if (!n) {
		syslog(LOG_INFO, "store: no apps area\n");
		return false;
	}
	struct appstore_flash fl = {.map = flash_map, .program = flash_program, .erase = flash_erase};
	for (unsigned i = 0; i < n && fl.nspans < APPSTORE_MAX_SPANS; i++)
		fl.span[fl.nspans++] =
		        (struct appstore_span){p[i].start, p[i].size, p[i].block, !p[i].writable};
	snprintf(g_core_version, sizeof(g_core_version), "%d.%d", FW89_API_VERSION_MAJOR,
	        FW89_API_VERSION_MINOR);
	unsigned nabi = module_abi(g_abi, sizeof(g_abi) / sizeof(g_abi[0]));
	struct appstore_env env = {.core_version = g_core_version,
	        .core_id = core_id(),
	        .resolve_core = resolve_core,
	        .abi = g_abi,
	        .abi_count = nabi,
	        .data_window = MEMPROT_WINDOW_START,
	        .data_window_size = WINDOW_HALF,
	        .hot_window = MEMPROT_WINDOW_START + WINDOW_HALF,
	        .hot_window_size = WINDOW_HALF,
	        .in_use = in_use,
	        .map_data = map_data,
	        .map_hot = map_hot,
	        .unmap = unmap,
	        .progress = progress,
	        .step = lib_step,
	        .relinking = relinking};
	uint32_t t0 = now_ms(), stale_bytes;
	g_flash_us = 0;
	int ret = appstore_mount(&g_s, &fl, &env, false);
	if (ret) {
		syslog(LOG_ERR, "store: mount failed: %s\n", g_s.error);
		return false;
	}
	g_ok = true;
	if (!g_defer_relink || !appstore_stale(&g_s, &stale_bytes)) {
		appstore_relink(&g_s);
		mount_said(t0);
	}
	static bool registered;
	if (!registered)
		appfs_register(&g_fs);
	registered = true;
	return true;
}

/* Installed libraries the image itself holds (core_library_open), by what holds them: a store
 * job stops that after closing the apps (D111, owner 2026-12-19: "just stop the music"). */
enum { HOLD_AUDIO, HOLD_VIDEO, HOLD_JAVA, HOLDS };
static const char *const g_hold_keys[HOLDS] = {"store.stop_audio", "store.stop_video",
        "store.stop_java"};
#define HELD_MAX 8
static struct {
	const void *m;
	int by;
} g_held[HELD_MAX];

/* What holds an installed library now: a mask of 1 << HOLD_*. Store held. */
static unsigned held_by(void) {
	unsigned mask = 0;
	for (unsigned i = 0; i < HELD_MAX; i++)
		if (g_held[i].m)
			mask |= 1u << g_held[i].by;
	return mask;
}

/* A library the core itself calls (the video engine's FFmpeg, D111): opened as for a program,
 * which keeps the store from writing while it is in use, and its exports looked up by name. */
static int core_library_open(int by, const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	if (!enter())
		return -EBUSY;
	const struct appstore_module *m = mounted() ? appstore_find(&g_s, name) : NULL;
	int ret = !m                               ? -ENOENT
	          : m->kind != FW89_MODULE_LIBRARY  ? -ENOEXEC
	          : m->state != APPSTORE_READY      ? -ENOEXEC
	                                            : appstore_open(&g_s, m);
	for (unsigned i = 0; !ret && i < n; i++) {
		uint32_t addr;
		ret = appstore_export(&g_s, m, names[i], &addr);
		if (ret) {
			syslog(LOG_WARNING, "store: %s exports no %s\n", name, names[i]);
			appstore_close(&g_s, m);
		} else
			addrs[i] = (void *)(uintptr_t)addr;
	}
	if (!ret) {
		*handle = m;
		for (unsigned i = 0; i < HELD_MAX; i++)
			if (!g_held[i].m) {
				g_held[i].m = m;
				g_held[i].by = by;
				break;
			}
	}
	unlock();
	return ret;
}

static void core_library_close(const void *handle) {
	lock();
	for (unsigned i = 0; i < HELD_MAX; i++)
		if (g_held[i].m == handle) {
			g_held[i].m = NULL;
			break;
		}
	appstore_close(&g_s, handle);
	unlock();
}

static int audio_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_AUDIO, name, names, n, addrs, handle);
}

static int video_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_VIDEO, name, names, n, addrs, handle);
}

static int java_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_JAVA, name, names, n, addrs, handle);
}

static const struct video_library_ops g_video_libs = {video_library_open, core_library_close};
static const struct dec_library_ops g_dec_libs = {audio_library_open, core_library_close};
static const struct java_library_ops g_java_libs = {java_library_open, core_library_close};

int fw89_store_start(void) {
	uint32_t bytes;
	lock();
	g_defer_relink = true;
	int stale = mounted() ? (int)appstore_stale(&g_s, &bytes) : 0;
	g_defer_relink = false;
	unlock();
	video_set_library_ops(&g_video_libs);
	dec_set_library_ops(&g_dec_libs);
	java_set_library_ops(&g_java_libs);
	return stale;
}

/* The open module that keeps the store from writing, or NULL. */
static const struct appstore_module *open_one(void) {
	for (unsigned i = 0; i < appstore_count(&g_s); i++) {
		const struct appstore_module *m = appstore_at(&g_s, i);
		if ((unsigned)m->opened > pin_holds(m))
			return m;
	}
	return NULL;
}

/* --- Queries ----------------------------------------------------------------------------------- */

bool fw89_store_available(void) {
	if (!enter())
		return g_ok;
	bool ok = mounted();
	unlock();
	return ok;
}

int fw89_store_count(void) {
	if (!enter())
		return 0;
	int n = mounted() ? (int)appstore_count(&g_s) : 0;
	unlock();
	return n;
}

static bool flasher_only(uint32_t addr) {
	for (unsigned k = 0; k < g_s.f.nspans; k++)
		if (addr >= g_s.f.span[k].start && addr - g_s.f.span[k].start < g_s.f.span[k].size)
			return g_s.f.span[k].readonly;
	return false;
}

/* The friendly name of a manifest (fw89/package.h), English in every language, or NULL. MF is
 * NUL-terminated records. */
static const char *manifest_title(const char *mf, size_t len) {
	return appstore_title(mf, len);
}

static const char *module_title(const struct appstore_module *m) {
	return manifest_title(m->manifest, m->manifest_len);
}

/* A package's friendly name: its first program's or app's, else its first module's with one. */
static const char *package_title(const char *bundle) {
	const char *any = NULL;
	for (unsigned i = 0; i < appstore_count(&g_s); i++) {
		const struct appstore_module *m = appstore_at(&g_s, i);
		if (m->kind == FW89_STORE_FILES || strcmp(m->bundle, bundle))
			continue;
		const char *t = module_title(m);
		if (m->kind != FW89_MODULE_LIBRARY)
			return t;
		if (!any)
			any = t;
	}
	return any;
}

/* The icon in app M's definition, which its entry names. */
static uint16_t module_icon(const struct appstore_module *m) {
	uint32_t at = 0;
	uint16_t icon;
	if (m->kind != FW89_MODULE_UI)
		return FW89_ICON_NONE;
	if (m->entry >= m->code && m->entry - m->code < m->code_size)
		at = m->code_size - (m->entry - m->code) >= sizeof(struct fw89_app_def) ? m->entry : 0;
	else if (m->entry >= m->data_va && m->entry - m->data_va < m->data_init)
		at = m->data_init - (m->entry - m->data_va) >= sizeof(struct fw89_app_def)
		             ? m->data + (m->entry - m->data_va)
		             : 0;
	if (!at)
		return FW89_ICON_NONE;
	memcpy(&icon, (const uint8_t *)(uintptr_t)at + offsetof(struct fw89_app_def, icon), sizeof(icon));
	return (icon & 0x3FF) < FW89_ICON_COUNT ? icon & 0x3FF : FW89_ICON_NONE;
}

/* The firmware's apps with a place of their own. By name too: packages from before "hidden" stay
 * installed over a firmware update. */
static bool module_hidden(const struct appstore_module *m) {
	static const char *const own[] = {"documents", "j2me", "music", "pictures", "video", "viewer"};
	if (m->kind != FW89_MODULE_UI)
		return false;
	for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++)
		if (!strcmp(m->name, own[i]))
			return true;
	return appstore_manifest(m, "hidden", 0) != NULL;
}

int fw89_store_item(int index, struct fw89_store_item *out) {
	if (!enter())
		return -ENOENT;
	const struct appstore_module *m =
	        mounted() && index >= 0 ? appstore_at(&g_s, (unsigned)index) : NULL;
	if (m)
		*out = (struct fw89_store_item){.name = m->name,
		        .title = m->kind == FW89_STORE_FILES ? package_title(m->bundle) : module_title(m),
		        .version = m->version,
		        .bundle = m->bundle,
		        .missing = m->missing,
		        .kind = m->kind,
		        .state = m->state,
		        .icon = module_icon(m),
		        .hidden = module_hidden(m),
		        .size = m->size,
		        .code_size = m->code_size,
		        .hot_size = m->hot_size,
		        .data_size = m->data_size,
		        .files = m->kind == FW89_STORE_FILES ? m->res_count : 0,
		        .open = m->opened > 0,
		        .flasher_only = flasher_only(m->addr)};
	unlock();
	return m ? 0 : -ENOENT;
}

int fw89_store_find(const char *name) {
	char buf[APPSTORE_NAME_MAX + 1];
	name = bare_name(name, buf, sizeof(buf));
	if (!enter())
		return -ENOENT;
	int found = -ENOENT;
	for (unsigned i = 0; mounted() && i < appstore_count(&g_s); i++) {
		const struct appstore_module *m = appstore_at(&g_s, i);
		if (m->kind != FW89_STORE_FILES && !strcmp(m->name, name)) {
			found = (int)i;
			break;
		}
	}
	unlock();
	return found;
}

int fw89_store_requires(int index, unsigned k, char *provider, size_t plen, char *min,
        size_t mlen) {
	if (!enter())
		return 0;
	const struct appstore_module *m =
	        mounted() && index >= 0 ? appstore_at(&g_s, (unsigned)index) : NULL;
	const char *r = m ? appstore_manifest(m, "requires", k) : NULL;
	int ret = 0;
	if (r) {
		const char *ge = strstr(r, ">=");
		size_t n = ge ? (size_t)(ge - r) : strlen(r);
		snprintf(provider, plen, "%.*s", (int)n, r);
		snprintf(min, mlen, "%s", ge ? ge + 2 : "");
		ret = 1;
	}
	unlock();
	return ret;
}

void fw89_store_space(uint32_t *free_bytes, uint32_t *total) {
	*free_bytes = *total = 0;
	if (!enter())
		return;
	if (mounted())
		appstore_space(&g_s, free_bytes, total);
	unlock();
}

/* --- Install and uninstall --------------------------------------------------------------------- */

/* A line for the user from the store's outcome for NAME. */
static int outcome(int ret, const char *name, const char *detail, char *why, size_t len) {
	const char *key = "store.failed";
	long n = 0;
	if (!ret) {
		const struct appstore_module *m = appstore_find(&g_s, name);
		key = m && m->state == APPSTORE_WAITING ? "store.waiting" : "store.installed";
		detail = m ? m->missing : "";
	} else if (ret == -ENOSPC) {
		uint32_t free_bytes, total;
		appstore_space(&g_s, &free_bytes, &total);
		key = "store.no_space";
		n = (long)(free_bytes / 1024);
	} else if (ret == -ENOEXEC) {
		key = "program.not_module";
	}
	module_say(why, len, key, name, n, detail);
	syslog(ret ? LOG_WARNING : LOG_INFO, "store: %s (%d)\n", why, ret);
	return ret;
}

static bool refuse_writes(char *why, size_t len) {
	if (!mounted()) {
		module_say(why, len, "store.no_area", "", 0, NULL);
		return true;
	}
	const struct appstore_module *busy = open_one();
	if (busy) {
		module_say(why, len, "store.close_first", busy->name, 0, NULL);
		return true;
	}
	pins_close();
	return false;
}

static const char *stem(const char *path, char *out, size_t len) {
	const char *b = strrchr(path, '/');
	b = b ? b + 1 : path;
	const char *dot = strrchr(b, '.');
	snprintf(out, len, "%.*s", (int)(dot && dot > b ? dot - b : (long)strlen(b)), b);
	return out;
}

static uint32_t rd16(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t rd32(const uint8_t *p) {
	return rd16(p) | rd16(p + 2) << 16;
}

/* The entry of a zip's central directory at *CD: its name and bytes (inflated into *FREE_ME if
 * packed). With ONLY, an entry of another name is checked but not unpacked: *DATA is NULL. */
static int zip_entry(const uint8_t *z, size_t zlen, uint32_t *cd, const char *only,
        char name[PKG_MEMBER_MAX + 1], const uint8_t **data, uint32_t *size, uint8_t **free_me) {
	*free_me = NULL;
	*data = NULL;
	*size = 0;
	if (*cd > zlen || zlen - *cd < 46 || rd32(z + *cd) != 0x02014b50)
		return -EINVAL;
	const uint8_t *e = z + *cd;
	uint32_t method = rd16(e + 10), csize = rd32(e + 20), usize = rd32(e + 24);
	uint32_t fn = rd16(e + 28), extra = rd16(e + 30), comment = rd16(e + 32), lh = rd32(e + 42);
	if (fn + extra + comment > zlen - *cd - 46 || memchr(e + 46, 0, fn))
		return -EINVAL;
	if (fn > PKG_MEMBER_MAX)
		return -ENAMETOOLONG;
	memcpy(name, e + 46, fn);
	name[fn] = 0;
	*cd += 46 + fn + extra + comment;
	if (lh > zlen || zlen - lh < 30 || rd32(z + lh) != 0x04034b50)
		return -EINVAL;
	uint32_t header = 30 + rd16(z + lh + 26) + rd16(z + lh + 28);
	if (header > zlen - lh)
		return -EINVAL;
	uint32_t at = lh + header;
	if (at > zlen || csize > zlen - at || usize > PKG_MAX)
		return -EINVAL;
	if (only && strcmp(name, only))
		return method == 0 || method == 8 ? 0 : -ENOTSUP;
	if (method == 0) {
		if (csize != usize)
			return -EINVAL;
		*data = z + at;
		*size = csize;
		return 0;
	}
	if (method != 8)
		return -ENOTSUP;
	*free_me = malloc(usize ? usize : 1);
	if (!*free_me)
		return -ENOMEM;
	long got = fw89_inflate(*free_me, usize, z + at, csize);
	if (got != (long)usize) {
		free(*free_me);
		*free_me = NULL;
		return got < 0 ? (int)got : -EINVAL;
	}
	*data = *free_me;
	*size = usize;
	return 0;
}

static bool is_share(const char *name) {
	return !strncmp(name, "share/", 6) && name[6] && name[strlen(name) - 1] != '/';
}

/* A .pkg89's share/ files, for appstore_install_resources. */
struct shares {
	unsigned n;
	const char **names;
	const void **datas;
	uint32_t *lens;
	uint8_t **frees;
	char (*text)[PKG_MEMBER_MAX + 1];
};

static int shares_alloc(struct shares *f, unsigned n) {
	f->names = calloc(n, sizeof(*f->names));
	f->datas = calloc(n, sizeof(*f->datas));
	f->lens = calloc(n, sizeof(*f->lens));
	f->frees = calloc(n, sizeof(*f->frees));
	f->text = calloc(n, sizeof(*f->text));
	return f->names && f->datas && f->lens && f->frees && f->text ? 0 : -ENOMEM;
}

static void shares_free(struct shares *f) {
	for (unsigned i = 0; i < f->n; i++)
		free(f->frees[i]);
	free(f->names);
	free(f->datas);
	free(f->lens);
	free(f->frees);
	free(f->text);
}

/* The central directory of the zip Z: its offset and how many entries it has. */
static bool zip_open(const uint8_t *z, size_t zlen, uint32_t *cd, uint32_t *count) {
	for (size_t i = zlen >= 22 ? zlen - 22 : 0; i && i + 65558 >= zlen; i--)
		if (rd32(z + i) == 0x06054b50) {
			*count = rd16(z + i + 10);
			*cd = rd32(z + i + 16);
			return true;
		}
	return false;
}

/* What install_zip makes of one: the bundle it is, the last module it installed, and why not. */
struct installing {
	char bundle[APPSTORE_NAME_MAX + 1], last[APPSTORE_NAME_MAX + 1], msg[160];
};

/* The bundle is the package's name (its "manifest", fw89pkg.py pkg), else what IN has. */
static void manifest_name(const uint8_t *data, uint32_t size, struct installing *in) {
	for (uint32_t k = 0; k + 5 < size; k++)
		if ((k == 0 || data[k - 1] == '\n') && !memcmp(data + k, "name=", 5)) {
			uint32_t e = k + 5;
			while (e < size && data[e] != '\n' && data[e] != '\r')
				e++;
			if (e - k - 5 > 0 && e - k - 5 <= APPSTORE_NAME_MAX)
				snprintf(in->bundle, sizeof(in->bundle), "%.*s", (int)(e - k - 5), data + k + 5);
		}
}

/* A .pkg89: every module in it, then its share/ files, as one bundle. One of packages (fw89pkg.py
 * collect) has only .pkg89 members: each is installed as the package it is, and IN ends as the
 * last one's when that fails. */
static int install_zip(const uint8_t *z, size_t zlen, bool inner, struct installing *in) {
	uint32_t count, cd, packed = 0;
	unsigned done = 0, nfiles = 0;
	struct shares files = {0};
	if (!zip_open(z, zlen, &cd, &count))
		return -ENOEXEC;
	int ret = 0;
	for (uint32_t i = 0, at = cd; !ret && i < count; i++) {
		char name[PKG_MEMBER_MAX + 1];
		const uint8_t *data;
		uint32_t size, entry = at;
		uint8_t *mem;
		ret = zip_entry(z, zlen, &at, "manifest", name, &data, &size, &mem);
		if (ret)
			break;
		nfiles += is_share(name);
		if (ends_with(name, ".pkg89"))
			packed += rd32(z + entry + 24);
		if (data)
			manifest_name(data, size, in);
		free(mem);
	}
	if (!ret && packed && inner)
		ret = -ENOEXEC;
	if (!ret && packed)
		atomic_store(&g_pr.all, packed);
	if (!ret && nfiles)
		ret = shares_alloc(&files, nfiles);
	for (uint32_t i = 0, at = cd; !ret && i < count; i++) {
		char name[PKG_MEMBER_MAX + 1];
		const uint8_t *data;
		uint32_t size;
		uint8_t *mem;
		ret = zip_entry(z, zlen, &at, NULL, name, &data, &size, &mem);
		if (ret)
			break;
		if (packed && ends_with(name, ".pkg89")) {
			struct installing *sub = calloc(1, sizeof(*sub));
			ret = sub ? 0 : -ENOMEM;
			if (sub) {
				step_to(-1);
				progress_part(size);
				stem(name, sub->bundle, sizeof(sub->bundle));
				ret = install_zip(data, size, true, sub);
				atomic_store(&g_pr.file, 0); /* never counted twice */
				atomic_fetch_add(&g_pr.before, size);
				syslog(LOG_INFO, "store: package %s (%d)\n", sub->bundle, ret);
				if (ret)
					*in = *sub;
			}
			free(sub);
			done++;
			free(mem);
		} else if (!packed && is_module_file(name)) {
			ret = appstore_install(&g_s, data, size, in->bundle, in->msg, sizeof(in->msg));
			if (!ret) {
				done++;
				snprintf(in->last, sizeof(in->last), "%s", g_s.installed);
			}
			free(mem);
		} else if (is_share(name)) {
			unsigned k = files.n++;
			strcpy(files.text[k], name + 6);
			files.names[k] = files.text[k];
			files.datas[k] = data;
			files.lens[k] = size;
			files.frees[k] = mem;
		} else {
			free(mem);
		}
	}
	if (!ret && !done)
		ret = -ENOEXEC;
	if (ret == -ENAMETOOLONG)
		snprintf(in->msg, sizeof(in->msg), "a file name in it is over %d bytes", PKG_MEMBER_MAX);
	if (!ret && files.n && !packed)
		ret = appstore_install_resources(&g_s, in->bundle, files.n, files.names, files.datas,
		        files.lens, in->msg, sizeof(in->msg));
	shares_free(&files);
	return ret;
}

static int install_pkg(const char *path, char *why, size_t len) {
	struct installing in = {0};
	stem(path, in.bundle, sizeof(in.bundle));
	size_t zlen;
	int err = 0;
	uint8_t *z = read_file(path, PKG_MAX, &zlen, &err);
	if (!z)
		return outcome(err ? err : -EIO, in.bundle, "", why, len);
	int ret = install_zip(z, zlen, false, &in);
	free(z);
	return outcome(ret, !ret && in.last[0] ? in.last : in.bundle, in.msg, why, len);
}

int fw89_store_install(const char *path, char *why, size_t len) {
	lock();
	int ret;
	char name[APPSTORE_NAME_MAX + 1];
	if (refuse_writes(why, len)) {
		ret = -EBUSY;
	} else if (ends_with(path, ".pkg89")) {
		ret = install_pkg(path, why, len);
	} else {
		size_t flen;
		int err = 0;
		uint8_t *elf = read_file(path, PKG_MAX, &flen, &err);
		char msg[160] = "";
		stem(path, name, sizeof(name));
		if (!elf) {
			ret = outcome(err ? err : -EIO, name, "", why, len);
		} else {
			ret = appstore_install(&g_s, elf, flen, NULL, msg, sizeof(msg));
			ret = outcome(ret, ret ? name : g_s.installed, msg, why, len);
			free(elf);
		}
	}
	step_to(-1);
	unlock();
	return ret;
}

/* Whether some record is of package NAME. */
static bool is_package(const char *name) {
	for (unsigned i = 0; i < g_s.n; i++)
		if (g_s.live[i] && !strcmp(g_s.rec[i].bundle, name))
			return true;
	return false;
}

/* ARG names a package ("NAME.pkg89", or a bare NAME that a package has) or else a module. */
static bool names_package(const char *arg, const char *name) {
	if (ends_with(arg, ".pkg89"))
		return true;
	return !is_module_file(arg) && is_package(name);
}

/* Up to LEN bytes of the file at offset OFF into BUF: how many, or -1. */
static ssize_t read_at(int fd, uint32_t off, void *buf, size_t len) {
	if (lseek(fd, (off_t)off, SEEK_SET) != (off_t)off)
		return -1;
	size_t got = 0;
	while (got < len) {
		ssize_t r = read(fd, (uint8_t *)buf + got, len - got);
		if (r <= 0)
			break;
		got += (size_t)r;
	}
	return (ssize_t)got;
}

/* A .pkg89's manifest (its first member, stored: fw89pkg.py pkg): its "title" lines. */
static bool pkg_file_title(int fd, char *out, size_t len) {
	static char buf[1024];
	ssize_t n = read_at(fd, 0, buf, sizeof(buf) - 1);
	if (n < 30 || rd32((uint8_t *)buf) != 0x04034b50 || rd16((uint8_t *)buf + 8) != 0)
		return false;
	uint32_t size = rd32((uint8_t *)buf + 18), nl = rd16((uint8_t *)buf + 26),
	         xl = rd16((uint8_t *)buf + 28), at = 30 + nl + xl;
	if (nl != 8 || at > (uint32_t)n || memcmp(buf + 30, "manifest", 8))
		return false;
	/* The title comes before the lists, which may be long. */
	if (size > (uint32_t)n - at)
		size = (uint32_t)n - at;
	/* Lines become records. */
	char *mf = buf + at;
	for (uint32_t i = 0; i < size; i++)
		if (mf[i] == '\n' || mf[i] == '\r')
			mf[i] = 0;
	mf[size] = 0;
	const char *t = manifest_title(mf, size + 1);
	if (t)
		snprintf(out, len, "%s", t);
	return t != NULL;
}

/* A module file's .fw89.manifest section: its title records. */
static bool elf_file_title(int fd, char *out, size_t len) {
	uint8_t eh[52], sh[40];
	if (read_at(fd, 0, eh, sizeof(eh)) != sizeof(eh) || memcmp(eh, "\177ELF\1\1", 6))
		return false;
	uint32_t shoff = rd32(eh + 32), shentsize = rd16(eh + 46), shnum = rd16(eh + 48),
	         shstrndx = rd16(eh + 50);
	if (shentsize != sizeof(sh) || shstrndx >= shnum ||
	        read_at(fd, shoff + shstrndx * shentsize, sh, sizeof(sh)) != sizeof(sh))
		return false;
	uint32_t names = rd32(sh + 16), names_size = rd32(sh + 20);
	for (uint32_t i = 1; i < shnum; i++) {
		char name[16];
		if (read_at(fd, shoff + i * shentsize, sh, sizeof(sh)) != sizeof(sh))
			return false;
		uint32_t at = rd32(sh + 0);
		if (at >= names_size || read_at(fd, names + at, name, sizeof(name)) != sizeof(name) ||
		        memcmp(name, ".fw89.manifest", 15))
			continue;
		uint32_t size = rd32(sh + 20);
		char *mf = size && size <= 4096 ? malloc(size + 1) : NULL;
		bool ok = mf && read_at(fd, rd32(sh + 16), mf, size) == (ssize_t)size;
		const char *t = NULL;
		if (ok) {
			mf[size] = 0;
			t = manifest_title(mf, size + 1);
			if (t)
				snprintf(out, len, "%s", t);
		}
		free(mf);
		return t != NULL;
	}
	return false;
}

int fw89_store_title(const char *what, char *out, size_t len) {
	char buf[APPSTORE_NAME_MAX + 1], bundle[APPSTORE_NAME_MAX + 1];
	const char *t = NULL;
	bool found = false;
	if (strncmp(what, "/app/", 5) && strchr(what, '/')) {
		int fd = open(what, O_RDONLY);
		if (fd < 0)
			return -ENOENT;
		bool pkg = ends_with(what, ".pkg89");
		found = pkg ? pkg_file_title(fd, out, len) : elf_file_title(fd, out, len);
		close(fd);
		return found ? 0 : -ENOENT;
	}
	if (!enter())
		return -ENOENT;
	if (mounted()) {
		const struct appstore_module *m = NULL;
		if (!strncmp(what, "/app/share/", 11)) {
			t = package_title(what + 11);
		} else if (!strncmp(what, "/app/", 5)) {
			if (made_from(what + 5, &m, bundle))
				t = m ? module_title(m) : package_title(bundle);
		} else {
			const char *name = bare_name(what, buf, sizeof(buf));
			if (names_package(what, name))
				t = package_title(name);
			else if ((m = appstore_find(&g_s, name)))
				t = module_title(m);
		}
		if (t)
			snprintf(out, len, "%s", t);
	}
	unlock();
	return t ? 0 : -ENOENT;
}

int fw89_store_uninstall(const char *arg, char *why, size_t len) {
	char buf[APPSTORE_NAME_MAX + 1];
	const char *name = bare_name(arg, buf, sizeof(buf));
	lock();
	progress_start(0);
	step_to(ST_REMOVE);
	int ret = -EBUSY;
	if (!refuse_writes(why, len)) {
		char msg[160] = "";
		bool pkg = names_package(arg, name);
		ret = pkg ? appstore_uninstall_package(&g_s, name, msg, sizeof(msg))
		          : appstore_uninstall(&g_s, name, msg, sizeof(msg));
		const char *kept = pkg && !ret ? strstr(msg, ", but ") : NULL;
		char lib[APPSTORE_NAME_MAX + 1] = "";
		if (kept)
			sscanf(kept + 6, "%31s", lib);
		const char *key = kept && *lib     ? "store.uninstalled_kept"
		                  : !ret           ? "store.uninstalled"
		                  : ret == -ENOENT ? "store.not_installed"
		                  : ret == -EBUSY  ? "store.lib_in_use"
		                                   : "store.failed";
		module_say(why, len, key, name, 0, kept && *lib ? lib : msg);
		syslog(ret ? LOG_WARNING : LOG_INFO, "store: %s (%d)\n", why, ret);
	}
	step_to(-1);
	unlock();
	return ret;
}

/* --- Jobs ------------------------------------------------------------------------------------- */
#define JOB_STACK    16384

static struct {
	pthread_t thread;
	bool started; /* not yet collected */
	atomic_bool ended;
	int kind, ret;
	char arg[512], name[APPSTORE_NAME_MAX + 1], why[160]; /* arg: as long as Files' paths */
} g_job;

static int relink_job(char *why, size_t len) {
	lock();
	relink_now();
	unsigned waiting = 0;
	for (unsigned i = 0; i < appstore_count(&g_s); i++)
		waiting += appstore_at(&g_s, i)->state != APPSTORE_READY &&
		           appstore_at(&g_s, i)->kind != FW89_STORE_FILES;
	unlock();
	snprintf(why, len, "%s", fw89_tr(waiting ? "store.relink_partly" : "store.relinked"));
	return waiting ? -ENOEXEC : 0;
}

/* --- Closing what runs before a job writes (D111, owner 2026-12-19: "Do not refuse, just close
 * it", then: close every running app, the install screen warns) ------------------------------- */

/* The app that started the store job (fw89_store_run): refused, not closed, when the job removes
 * or replaces it. */
static char g_keep[32];

#define CLOSE_MAX     16
#define CLOSE_WAIT_MS 10000
#define THREAD_WAIT_MS 30000 /* a name lookup without an answer takes longer than an app's close */

static struct {
	char name[CLOSE_MAX][APPSTORE_NAME_MAX + 1];
	unsigned n;
	/* 1: the UI thread is to close them (fw89_store_job_get), 2: it did; 3: it is to stop what
	 * holds a library (stop), 4: it did */
	atomic_int phase;
	char closed[CLOSE_MAX][48]; /* the last job's, as shown, for fw89_store_job_closed */
	unsigned nclosed;
	unsigned stop, stopped; /* masks of 1 << HOLD_*: to stop, and the last job stopped */
} g_close;

static void close_add(const char *name, size_t n) {
	if (g_close.n == CLOSE_MAX || n > APPSTORE_NAME_MAX)
		return;
	snprintf(g_close.name[g_close.n++], APPSTORE_NAME_MAX + 1, "%.*s", (int)n, name);
}

/* Whether the .pkg89 Z holds module NAME, itself or in one of its packages. */
static bool zip_has(const uint8_t *z, size_t zlen, const char *want, bool inner) {
	uint32_t cd, count;
	bool found = false;
	if (!zip_open(z, zlen, &cd, &count))
		return false;
	for (uint32_t i = 0, at = cd; !found && i < count; i++) {
		char name[PKG_MEMBER_MAX + 1], buf[APPSTORE_NAME_MAX + 1];
		const uint8_t *data;
		uint32_t size, entry = at;
		uint8_t *mem;
		if (zip_entry(z, zlen, &at, "", name, &data, &size, &mem))
			break;
		if (is_module_file(name)) {
			found = !strcmp(bare_name(name, buf, sizeof(buf)), want);
		} else if (!inner && ends_with(name, ".pkg89") &&
		           !zip_entry(z, zlen, &entry, NULL, name, &data, &size, &mem)) {
			found = zip_has(data, size, want, true);
			free(mem);
		}
	}
	return found;
}

/* Whether an install of PATH replaces module WANT. */
static bool install_has(const char *path, const char *want) {
	size_t len;
	int err = 0;
	bool found = false;
	uint8_t *f = read_file(path, PKG_MAX, &len, &err);
	if (!f)
		return false;
	if (ends_with(path, ".pkg89")) {
		found = zip_has(f, len, want, false);
	} else {
		struct elfload *m = malloc(sizeof(*m));
		const char *name =
		        m && elfload_parse(m, f, len) >= 0 ? elfload_manifest(m, "name", 0) : NULL;
		found = name && !strcmp(name, want);
		free(m);
	}
	free(f);
	return found;
}

/* Whether the job removes or replaces module NAME. */
static bool job_targets(const char *name) {
	g_close.n = 0;
	if (g_job.kind == FW89_STORE_JOB_UNINSTALL) {
		char buf[APPSTORE_NAME_MAX + 1];
		const char *arg = bare_name(g_job.arg, buf, sizeof(buf));
		lock();
		if (names_package(g_job.arg, arg)) {
			for (unsigned i = 0; i < g_s.n; i++)
				if (g_s.live[i] && g_s.rec[i].kind != FW89_STORE_FILES &&
				        !strcmp(g_s.rec[i].bundle, arg))
					close_add(g_s.rec[i].name, strlen(g_s.rec[i].name));
		} else {
			close_add(arg, strlen(arg));
		}
		unlock();
	} else if (g_job.kind == FW89_STORE_JOB_INSTALL) {
		return install_has(g_job.arg, name);
	}
	for (unsigned i = 0; i < g_close.n; i++)
		if (!strcmp(g_close.name[i], name))
			return true;
	return false;
}

/* The apps and programs that run now, into g_close: how many. */
static unsigned close_collect(void) {
	const struct appstore_module *r[CLOSE_MAX];
	g_close.n = 0;
	lock();
	unsigned n = mounted() ? appstore_running(&g_s, r, CLOSE_MAX) : 0;
	for (unsigned i = 0; i < n && i < CLOSE_MAX; i++)
		close_add(r[i]->name, strlen(r[i]->name));
	unlock();
	return g_close.n;
}

/* The open ones among them: the name of one, or NULL. */
static const char *close_open(void) {
	const char *open = NULL;
	lock();
	for (unsigned i = 0; i < g_close.n && !open; i++) {
		const struct appstore_module *m = appstore_find(&g_s, g_close.name[i]);
		if (m && m->opened > 0)
			open = g_close.name[i];
	}
	unlock();
	return open;
}

static unsigned holders(void) {
	lock();
	unsigned mask = held_by();
	unlock();
	return mask;
}

/* Has the UI thread stop what in the image still holds an installed library, and waits for it
 * to let go: 0, or -EBUSY with why. */
static int stop_holders(char *why, size_t len) {
	unsigned mask = holders();
	if (!mask)
		return 0;
	g_close.stop = mask;
	syslog(LOG_INFO, "store: stopping %x for the job\n", mask);
	atomic_store(&g_close.phase, 3);
	uint32_t t0 = now_ms();
	while ((mask = holders()) != 0 && now_ms() - t0 < CLOSE_WAIT_MS)
		usleep(50 * 1000);
	atomic_store(&g_close.phase, 0);
	if (!mask)
		return 0;
	g_close.stopped &= ~mask;
	unsigned k = 0;
	while (!(mask & 1u << k))
		k++;
	module_say(why, len, "store.cant_close", fw89_tr(g_hold_keys[k]), 0, NULL);
	syslog(LOG_WARNING, "store: %s\n", why);
	return -EBUSY;
}

/* Has the UI thread close every installed app and program that runs, then stop what in the image
 * still holds an installed library (playback, a MIDlet), and waits until they are unloaded: 0, or
 * -EBUSY with why when one doesn't go in time, or the app that asked is one that the job removes
 * or replaces. */
static int close_targets(char *why, size_t len) {
	g_close.nclosed = 0;
	g_close.stopped = 0;
	bool keep_runs = false;
	if (g_keep[0]) {
		lock();
		const struct appstore_module *m = mounted() ? appstore_find(&g_s, g_keep) : NULL;
		keep_runs = m && m->opened > 0;
		unlock();
	}
	if (keep_runs && job_targets(g_keep)) {
		module_say(why, len, "store.close_first", g_keep, 0, NULL);
		return -EBUSY;
	}
	if (!close_collect())
		return stop_holders(why, len);
	syslog(LOG_INFO, "store: closing %u running for the job\n", g_close.n);
	atomic_store(&g_close.phase, 1);
	const char *open = close_open();
	uint32_t t0 = now_ms();
	while (open && now_ms() - t0 < CLOSE_WAIT_MS) {
		usleep(50 * 1000);
		open = atomic_load(&g_close.phase) == 2 ? close_open() : open;
	}
	atomic_store(&g_close.phase, 0);
	if (open) {
		unsigned k = 0;
		lock();
		for (unsigned i = 0; i < g_close.nclosed; i++) {
			const struct appstore_module *m = appstore_find(&g_s, g_close.name[i]);
			if (!m || m->opened <= 0)
				memmove(g_close.closed[k++], g_close.closed[i], sizeof(g_close.closed[0]));
		}
		unlock();
		g_close.nclosed = k;
		module_say(why, len, "store.cant_close", open, 0, NULL);
		syslog(LOG_WARNING, "store: %s\n", why);
		return -EBUSY;
	}
	return stop_holders(why, len);
}

/* The installed module whose code a thread that a closed app left behind (threads.c) still runs. */
static const char *thread_holder(void) {
	const char *name = NULL;
	lock();
	for (unsigned i = 0; i < g_s.n && !name; i++) {
		const struct appstore_module *m = &g_s.rec[i];
		if (m->code_size && module_thread_in(m->code, m->code + m->code_size))
			name = m->name;
	}
	unlock();
	return name;
}

/* Waits for those threads, as the job erases and moves code: 0, or -EBUSY with why. */
static int wait_threads(char *why, size_t len) {
	const char *name;
	uint32_t t0 = now_ms();
	while ((name = thread_holder()) != NULL && now_ms() - t0 < THREAD_WAIT_MS)
		usleep(50 * 1000);
	if (!name)
		return 0;
	module_say(why, len, "store.cant_close", name, 0, NULL);
	syslog(LOG_WARNING, "store: %s\n", why);
	return -EBUSY;
}

/* On the UI thread, from fw89_store_job_get: the closes close_targets asked for. The dialog of
 * an app closed here goes with it: its job's result is then a toast. */
static void close_now(void) {
	if (atomic_load(&g_close.phase) == 3) {
		if (g_close.stop & 1u << HOLD_AUDIO) {
			struct fw89_playback p;
			sdk_media_call(MEDIAD_REQ_STOP, NULL, NULL);
			if (!fw89_audio_state(&p) && p.state != FW89_PLAY_STOPPED)
				fw89_audio_stop();
		}
		if (g_close.stop & 1u << HOLD_JAVA)
			fw89_java_stop();
		g_close.stopped = g_close.stop;
		atomic_store(&g_close.phase, 4);
		return;
	}
	if (atomic_load(&g_close.phase) != 1)
		return;
	for (unsigned i = 0; i < g_close.n; i++) {
		snprintf(g_close.closed[i], sizeof(g_close.closed[i]), "%s", shown_name(g_close.name[i]));
		fw89_app *app = g_run.s ? fw89_screen_app(g_run.s) : NULL;
		const struct fw89_app_def *def = app ? fw89_app_def(app) : NULL;
		if (def && def->id && !strcmp(def->id, g_close.name[i]))
			g_run.s = NULL;
		sdk_ui_close_module(g_close.name[i]);
		module_stop_named(g_close.name[i]);
	}
	g_close.nclosed = g_close.n;
	atomic_store(&g_close.phase, 2);
}

static void *job_main(void *arg) {
	(void)arg;
	g_job.ret = close_targets(g_job.why, sizeof(g_job.why));
	if (!g_job.ret)
		g_job.ret = wait_threads(g_job.why, sizeof(g_job.why));
	if (!g_job.ret)
		g_job.ret = g_job.kind == FW89_STORE_JOB_RELINK ? relink_job(g_job.why, sizeof(g_job.why))
		            : g_job.kind == FW89_STORE_JOB_INSTALL
		                    ? fw89_store_install(g_job.arg, g_job.why, sizeof(g_job.why))
		                    : fw89_store_uninstall(g_job.arg, g_job.why, sizeof(g_job.why));
	g_keep[0] = 0;
	atomic_store(&g_job.ended, true);
	atomic_store(&g_job_running, false);
	return NULL;
}

static int job_start(int kind, const char *arg, const char *caller) {
	if (atomic_load(&g_job_running))
		return -EBUSY;
	if (strlen(arg) >= sizeof(g_job.arg))
		return -ENAMETOOLONG;
	if (g_job.started) /* ended, never collected: its screen went away */
		pthread_join(g_job.thread, NULL);
	g_job.started = false;
	snprintf(g_keep, sizeof(g_keep), "%s", caller);
	g_job.kind = kind;
	g_job.ret = 0;
	g_job.why[0] = 0;
	g_close.nclosed = 0;
	g_close.stopped = 0;
	char buf[APPSTORE_NAME_MAX + 1];
	snprintf(g_job.arg, sizeof(g_job.arg), "%s", arg);
	if (kind == FW89_STORE_JOB_INSTALL)
		stem(arg, g_job.name, sizeof(g_job.name));
	else
		snprintf(g_job.name, sizeof(g_job.name), "%s", bare_name(arg, buf, sizeof(buf)));
	atomic_store(&g_pr.step, -1);
	atomic_store(&g_job.ended, false);
	atomic_store(&g_job_running, true);
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = JOB_PRIORITY};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, JOB_STACK);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int ret = pthread_create(&g_job.thread, &attr, job_main, NULL);
	pthread_attr_destroy(&attr);
	if (ret) {
		atomic_store(&g_job_running, false);
		return -ret;
	}
	pthread_setname_np(g_job.thread, "store");
	g_job.started = true;
	return 0;
}

int fw89_store_job_get(char *name, size_t nlen, unsigned *percent, const char **step) {
	if (!g_job.started)
		return -ENOENT;
	close_now();
	if (g_job.kind == FW89_STORE_JOB_RELINK) {
		unsigned done = atomic_load(&g_relink_done), total = atomic_load(&g_relink_total);
		uint32_t bytes = atomic_load(&g_relink_bytes), programmed = atomic_load(&g_pr.programmed);
		snprintf(name, nlen, "%s %u/%u", fw89_tr("store.relinking"),
		        done < total ? done + 1 : total, total);
		*percent = bytes ? (unsigned)((uint64_t)(programmed < bytes ? programmed : bytes) * 99 / bytes)
		                 : 0;
		*step = fw89_tr("store.step_relink");
		return atomic_load(&g_job.ended) ? 0 : 1;
	}
	snprintf(name, nlen, "%s", g_job.name);
	int st;
	*percent = job_percent(&st);
	*step = fw89_tr(g_step_keys[st >= 0 ? st
	                        : g_job.kind == FW89_STORE_JOB_INSTALL ? ST_CHECK
	                                                               : ST_REMOVE]);
	return atomic_load(&g_job.ended) ? 0 : 1;
}

/* The job's size for the user, "" while there is none: the apps' written part and the whole of a
 * relink, or the installed file. */
static void job_size(char *buf, size_t len) {
	bool relink = g_job.kind == FW89_STORE_JOB_RELINK;
	uint32_t all = atomic_load(relink ? &g_relink_bytes : &g_job_file);
	uint32_t done = atomic_load(&g_pr.programmed);
	char whole[16], part[16];
	buf[0] = 0;
	if (!all || g_job.kind == FW89_STORE_JOB_UNINSTALL)
		return;
	fw89_format_size(whole, sizeof(whole), all);
	fw89_format_size(part, sizeof(part), done < all ? done : all);
	snprintf(buf, len, "%s%s%s", relink ? part : "", relink ? " / " : "", whole);
}

int fw89_store_job_end(int *ret, char *why, size_t len) {
	if (!g_job.started)
		return -ENOENT;
	if (!atomic_load(&g_job.ended))
		return -EBUSY;
	pthread_join(g_job.thread, NULL);
	g_job.started = false;
	*ret = g_job.ret;
	snprintf(why, len, "%s", g_job.why);
	return 0;
}

/* The labels of the holders in MASK (1 << HOLD_*), "A, B" in OUT: how many. */
static unsigned hold_list(unsigned mask, char *out, size_t len) {
	unsigned n = 0;
	size_t o = 0;
	if (len)
		out[0] = 0;
	for (unsigned k = 0; k < HOLDS && o + 1 < len; k++)
		if (mask & 1u << k) {
			int w = snprintf(out + o, len - o, "%s%s", n++ ? ", " : "", fw89_tr(g_hold_keys[k]));
			o += w > 0 ? (size_t)w : 0;
		}
	return n;
}

unsigned fw89_store_job_closed(char *line, size_t len) {
	char names[160], stops[80];
	if (len)
		line[0] = 0;
	name_list(g_close.closed[0], g_close.nclosed, sizeof(g_close.closed[0]), false, names,
	        sizeof(names));
	unsigned nstops = hold_list(g_close.stopped, stops, sizeof(stops));
	if (g_close.nclosed && nstops)
		module_say(line, len, "store.closed_stopped", names, 0, stops);
	else if (g_close.nclosed)
		module_say(line, len, "store.closed", names, 0, NULL);
	else if (nstops)
		module_say(line, len, "store.stopped", stops, 0, NULL);
	return g_close.nclosed + nstops;
}

unsigned fw89_store_close_note(char *text, size_t len) {
	char names[256];
	const struct appstore_module *r[CLOSE_MAX];
	char found[CLOSE_MAX][APPSTORE_NAME_MAX + 1];
	unsigned n = 0, mask = 0;
	if (enter()) {
		n = mounted() ? appstore_running(&g_s, r, CLOSE_MAX) : 0;
		n = n < CLOSE_MAX ? n : CLOSE_MAX;
		for (unsigned i = 0; i < n; i++)
			snprintf(found[i], sizeof(found[i]), "%s", r[i]->name);
		mask = held_by();
		unlock();
	}
	/* A video plays only in an installed app, which goes with the apps. */
	if (n)
		mask &= ~(1u << HOLD_VIDEO);
	char apps[160], stops[80];
	name_list(found[0], n, sizeof(found[0]), true, apps, sizeof(apps));
	unsigned nstops = hold_list(mask, stops, sizeof(stops));
	snprintf(names, sizeof(names), "%s%s%s", apps, n && nstops ? ", " : "", stops);
	module_say(text, len,
	        nstops ? "store.stops_these" : n ? "store.closes_these" : "store.closes_all", names, 0,
	        NULL);
	return n + nstops;
}

/* --- Running (program.c) ----------------------------------------------------------------------- */

int store_open(const char *name, int kind, struct store_run *run, char *why, size_t len) {
	char buf[APPSTORE_NAME_MAX + 1];
	name = bare_name(name, buf, sizeof(buf));
	if (!enter()) {
		module_say(why, len, "store.busy", name, 0, NULL);
		return -EBUSY;
	}
	int ret = 0;
	uint64_t t0 = cpu_time_us();
	memset(&g_times, 0, sizeof(g_times));
	const struct appstore_module *m = mounted() ? appstore_find(&g_s, name) : NULL;
	g_times.find_us = (uint32_t)(cpu_time_us() - t0);
	if (!m) {
		module_say(why, len, "program.cant_read", name, 0, NULL);
		ret = -ENOENT;
	} else if (m->kind != kind) {
		module_say(why, len,
		        m->kind == FW89_MODULE_LIBRARY ? "program.library"
		        : kind == FW89_MODULE_UI       ? "program.not_app"
		                                       : "program.not_console",
		        name, 0, NULL);
		ret = -ENOEXEC;
	} else if (m->state != APPSTORE_READY) {
		module_say(why, len, m->state == APPSTORE_WAITING ? "store.waiting" : "store.rebuild",
		        name, 0, m->missing);
		ret = -ENOEXEC;
	} else if (m->opened) {
		module_say(why, len, "store.already", name, 0, NULL);
		ret = -EBUSY;
	} else {
		ret = appstore_open(&g_s, m);
		if (ret)
			module_say(why, len, ret == -ENOMEM ? "program.no_memory" : "program.cant_start",
			        name, (long)((m->data_size + m->hot_size) / 1024 + 1), NULL);
	}
	if (!ret) {
		run->handle = m;
		run->entry = m->entry;
		run->stack = m->stack;
		run->code = m->code;
		run->code_end = m->code + m->code_size;
		syslog(LOG_INFO, "program: %s opened at %08lx, code %lu bytes\n", name,
		        (unsigned long)m->code, (unsigned long)m->code_size);
	}
	g_times.total_us = (uint32_t)(cpu_time_us() - t0);
	unlock();
	return ret;
}

void store_last_open(struct store_open_times *t) {
	*t = g_times;
}

int store_relink_test(struct store_mount_times *t) {
	if (!enter())
		return -EBUSY;
	int ret = mounted() ? 0 : -ENODEV;
	for (unsigned i = 0; !ret && i < appstore_count(&g_s); i++)
		if (appstore_at(&g_s, i)->opened)
			ret = -EBUSY;
	if (!ret) {
		g_core_salt++;
		g_tried = false;
		ret = mounted() ? 0 : -EIO;
		*t = g_mount;
	}
	unlock();
	return ret;
}

int store_relink_prepare(void) {
	if (!enter())
		return -EBUSY;
	int ret = mounted() ? 0 : -ENODEV;
	for (unsigned i = 0; !ret && i < appstore_count(&g_s); i++)
		if (appstore_at(&g_s, i)->opened)
			ret = -EBUSY;
	if (!ret) {
		uint32_t bytes;
		g_core_salt++;
		g_tried = false;
		g_defer_relink = true;
		ret = mounted() ? (int)appstore_stale(&g_s, &bytes) : -EIO;
		g_defer_relink = false;
	}
	unlock();
	return ret;
}

void store_close(const void *handle) {
	lock();
	appstore_close(&g_s, handle);
	unlock();
}

#else /* host builds: no apps area */

int fw89_store_start(void) {
	return 0;
}

bool fw89_store_available(void) {
	return false;
}

int fw89_store_count(void) {
	return 0;
}

int fw89_store_item(int index, struct fw89_store_item *out) {
	(void)index;
	(void)out;
	return -ENOENT;
}

int fw89_store_find(const char *name) {
	(void)name;
	return -ENOENT;
}

int fw89_store_title(const char *what, char *out, size_t len) {
	(void)what;
	(void)out;
	(void)len;
	return -ENOENT;
}

int fw89_store_requires(int index, unsigned k, char *provider, size_t plen, char *min,
        size_t mlen) {
	(void)index, (void)k, (void)provider, (void)plen, (void)min, (void)mlen;
	return 0;
}

void fw89_store_space(uint32_t *free_bytes, uint32_t *total) {
	*free_bytes = *total = 0;
}

int fw89_store_install(const char *path, char *why, size_t len) {
	(void)path;
	module_say(why, len, "store.no_area", "", 0, NULL);
	return -ENODEV;
}

int fw89_store_uninstall(const char *name, char *why, size_t len) {
	(void)name;
	module_say(why, len, "store.no_area", "", 0, NULL);
	return -ENODEV;
}

static int job_start(int kind, const char *arg, const char *caller) {
	(void)kind, (void)arg, (void)caller;
	return -ENODEV;
}

int fw89_store_job_get(char *name, size_t nlen, unsigned *percent, const char **step) {
	(void)name, (void)nlen, (void)percent, (void)step;
	return -ENOENT;
}

static void job_size(char *buf, size_t len) {
	if (len)
		buf[0] = 0;
}

int fw89_store_job_end(int *ret, char *why, size_t len) {
	(void)ret, (void)why, (void)len;
	return -ENOENT;
}

unsigned fw89_store_job_closed(char *line, size_t len) {
	if (len)
		line[0] = 0;
	return 0;
}

unsigned fw89_store_close_note(char *text, size_t len) {
	module_say(text, len, "store.closes_all", "", 0, NULL);
	return 0;
}

int store_open(const char *name, int kind, struct store_run *run, char *why, size_t len) {
	(void)kind, (void)run;
	module_say(why, len, "program.cant_read", name, 0, NULL);
	return -ENOSYS;
}

void store_close(const void *handle) {
	(void)handle;
}

void store_last_open(struct store_open_times *t) {
	memset(t, 0, sizeof(*t));
}

int store_relink_test(struct store_mount_times *t) {
	memset(t, 0, sizeof(*t));
	return -ENOSYS;
}

int store_relink_prepare(void) {
	return -ENOSYS;
}
#endif

int fw89_store_job_start(int kind, const char *arg) {
	return job_start(kind, arg, "");
}

/* --- A job with a progress dialog -------------------------------------------------------------- */

void sdk_store_screen_closed(fw89_screen *s) {
	if (g_run.s == s) {
		g_run.s = NULL;
		g_run.done = NULL;
	}
}

static void run_poll(void *ctx) {
	(void)ctx;
	char name[48], why[160] = "";
	unsigned pct = 0;
	const char *step = "";
	if (fw89_store_job_get(name, sizeof(name), &pct, &step) == 1) {
		if (pct > g_run.shown)
			g_run.shown = pct;
		if (g_run.s) {
			char size[48];
			job_size(size, sizeof(size));
			fw89_progress_update(g_run.s, name, step, g_run.shown, size[0] ? size : NULL);
		}
		return;
	}
	int ret = -EIO;
	fw89_timer_stop(g_run.poll);
	g_run.poll = NULL;
	fw89_store_job_end(&ret, why, sizeof(why));
	fw89_screen *s = g_run.s;
	g_run.s = NULL;
	if (s) {
		fw89_progress_close(s);
		if (g_run.done) {
			g_run.done(s, ret, why);
			return;
		}
	}
	if (ret)
		fw89_error(why);
	else
		fw89_toast(why, FW89_ICON_CHECK);
}

int fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	char why[160], name[48];
	unsigned pct;
	fw89_app *app = s ? fw89_screen_app(s) : NULL;
	const struct fw89_app_def *def = app ? fw89_app_def(app) : NULL;
	const char *caller = def && def->id ? def->id : "";
	/* Not the app's timer: the job is collected even if the app ends meanwhile. */
	fw89_timer *poll = g_run.poll ? NULL : fw89_timer_start(NULL, 100, true, run_poll, NULL);
	int ret = g_run.poll ? -EBUSY : !poll ? -ENOMEM : job_start(kind, arg, caller);
	if (ret) {
		if (poll)
			fw89_timer_stop(poll);
		module_say(why, sizeof(why), ret == -EBUSY ? "store.busy" : "store.failed", arg, 0,
		        strerror(-ret));
		fw89_error(why);
		return ret;
	}
	g_run.s = s;
	g_run.poll = poll;
	g_run.shown = 0;
	g_run.done = done;
	const char *step = "";
	fw89_store_job_get(name, sizeof(name), &pct, &step);
	fw89_progress_show(s, kind == FW89_STORE_JOB_UNINSTALL ? FW89_ICON_TRASH : FW89_ICON_SQUARES_FOUR,
	        fw89_tr(kind == FW89_STORE_JOB_INSTALL  ? "store.installing"
	                : kind == FW89_STORE_JOB_RELINK ? "store.relink_title"
	                                                : "store.uninstalling"),
	        sdk_store_screen_closed);
	fw89_progress_update(s, name, step, 0, NULL);
	return 0;
}
