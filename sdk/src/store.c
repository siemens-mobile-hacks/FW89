/* SPDX-License-Identifier: MIT */
/*
 * The apps store on the phone (fw89/system/store.h, D111): lib/appstore over the board's apps
 * area (platform/apps_area.h), linked against the firmware's exports, with the data and hot
 * windows mapped by platform/memprot.h. Also the provider of /app (platform/appfs.h) and of the
 * installed programs that program.c runs by path (/app/bin/<name>).
 *
 * The store mounts at the first call (fw89_store_start at the UI's start): a module that calls
 * something this core has elsewhere is linked again then, before anything runs. The exports keep
 * their places (sdk/slots.txt), so an update seldom needs it.
 *
 * Writing the apps area busies a read-while-write partition, and a write may move any record:
 * nothing installed may run from it meanwhile, so the store writes only while no installed module
 * is open. A job closes every installed app and program that runs first (D111).
 *
 * The UI installs and uninstalls as jobs (fw89_store_job_start): a thread at JOB_PRIORITY, below
 * the UI, powerd and every thread that writes /data, does the work while the store's other calls
 * answer "busy" at once. On the phone a job takes seconds (an erase is about 1 s, a full write
 * buffer about 2 ms, polled), and done in the UI thread it starved powerd at the same priority
 * until the watchdog switched the phone off (D111).
 *
 * A package also runs without being installed (FW89_STORE_JOB_RUN): a second store, in memory
 * (g_ram), takes it from its file until the phone restarts or it is removed. What it has goes
 * before an installed module of the same name, for the apps, for /app and for the libraries the
 * image itself opens; it is linked to its own libraries first, then to the installed ones, and
 * never writes the apps area. It is all a RAM boot has.
 *
 * Console lines:
 *   store: <n> modules, <free> of <total> KiB free
 *   store: no apps area
 *   store: mount failed: <why>
 *   store: <n> records summed|listed
 *   store: <name> installed|uninstalled|... (the line for the user)
 *   store: step read|check|room|link|write|finish|remove <ms> ms, <n> erases, <k> KiB programmed
 */
#include <fw89/system/ui.h>
#include <fw89/system/ssh.h>
#include <fw89/system/app.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <syslog.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/fs.h>
#include <fw89/system/program.h>
#include <fw89/timer.h>
#include <fw89/system/download.h>
#include <fw89/system/rate.h>
#include <fw89/system/release.h>
#include <fw89/system/store.h>
#include <fw89/version.h>

#include <safefile/safefile.h>
#include <safefile/unfinished.h>

#include "module.h"
#include "pkgzip.h"
#include "sdk_port.h"

/* The same installer and close rules as a fresh install, with update wording. */
#define JOB_APP_UPDATE (-2)

/* fw89_store_run's job (below): its screen, NULL once the user closed the dialog or its app went. */
static struct {
	fw89_screen *s;
	int poll;
	unsigned shown;
	struct fw89_rate rate;
	char *temporary;
	char name[48], title[96]; /* what goes, or a temporary file: as the terminal and the user know it */
	void (*done)(fw89_screen *s, int ret, const char *why);
	int kind;
	bool hidden; /* the dialog, or its screen went: what S shows now is its own */
	bool stage;  /* an update whose packages wait for the firmware, which the screen's app holds */
	bool given_up; /* one whose app was closed */
	bool streamed; /* an install that can be cancelled */
} g_run;
static atomic_uint revision;

unsigned fw89_store_revision(void) {
	return atomic_load(&revision);
}

static atomic_bool g_stop; /* for the job of one given up or cancelled */

static bool ends_with(const char *name, const char *ext) {
	size_t n = strlen(name), e = strlen(ext);
	return n > e && !strcmp(name + n - e, ext);
}

#ifdef __NuttX__
static bool package_path(const char *path) {
	const char *dot = strrchr(path, '.');
	return dot && (!strcasecmp(dot, ".pkg89") || !strcasecmp(dot, ".zip"));
}

#endif

static bool is_module_file(const char *name) {
	return ends_with(name, ".elf") || ends_with(name, ".so");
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

/* Why, for the user: the phone's strerror() has no texts. */
static const char *reason(int err) {
	static char text[48];
	switch (err) {
		case -ENOENT:
		case -ENODEV:
			return fw89_tr("store.gone");
		case -ENOMEM:
			return fw89_tr("store.short_memory");
		case -EIO:
			return fw89_tr("store.unreadable");
	}
	snprintf(text, sizeof(text), "%s %d", fw89_tr("store.error_number"), -err);
	return text;
}

#ifdef __NuttX__
#include <malloc.h>

#include <platform/appfs.h>
#include <platform/apps_area.h>
#include <platform/cpu.h>
#include <platform/memprot.h>

#include <fw89/audio.h>
#include <fw89/bluetooth.h>
#include <fw89/system/java.h>

#include "appstore/appstore.h"
#include "release.h"
#ifdef FW89_CODEC_LIBRARIES
#include "audiod/aacenc.h"
#include <platform/codec_filter.h>
#endif
#include "audiod/decoder.h"
#ifdef FW89_BLUETOOTH
#include <bluetooth/service.h>
#endif
#include "bus/bus.h"
#include "mediad/msg.h"
#include "java/java.h"
#include "exports.h"
#include "video/video.h"

/* For the user: an installed app's own title (fw89_app_at), else NAME. UI thread. */
static const char *shown_name(const char *name) {
	const struct fw89_app_definition *def;
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && def->name && !strcmp(def->id, name))
			return fw89_tr(def->name);
	return name;
}

/* NAMES (N of them, each SIZE bytes apart) as "A, B, C" in OUT, each as shown_name has it if
 * SHOWN; "A, B, … +3" when they don't all fit. UI thread. */
static void name_list(const char *names, unsigned n, size_t size, bool shown, char *out, size_t len) {
	size_t o = 0;
	if (len)
		out[0] = 0;
	for (unsigned i = 0; i < n && o + 1 < len; i++) {
		const char *name = names + i * size, *comma = i ? ", " : "";
		if (shown)
			name = shown_name(name);
		size_t more = i + 1 < n ? sizeof(", … +99") - 1 : 0;
		if (o + strlen(comma) + strlen(name) + more >= len) {
			snprintf(out + o, len - o, "%s… +%u", comma, n - i);
			return;
		}
		o += (size_t)snprintf(out + o, len - o, "%s%s", comma, name);
	}
}

#define WINDOW_HALF ((MEMPROT_WINDOW_END - MEMPROT_WINDOW_START) / 2)
#define MAPS        32

/* Recursive by hand: the NuttX configuration has no mutex types. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_owner;
static unsigned g_depth;
static struct appstore g_s;
static struct appstore *g_ram; /* packages run without installing them, NULL before the first */
static bool g_tried, g_ok;
static char g_core_version[16];
static struct elfload_abi g_abi[64];
static struct {
	uint32_t va, size;
	void *mem;
} g_maps[MAPS];

static void close_late(void);

static void lock(void) {
	if (g_depth && pthread_equal(g_owner, pthread_self())) {
		g_depth++;
		return;
	}
	pthread_mutex_lock(&g_lock);
	g_owner = pthread_self();
	g_depth = 1;
	close_late();
}

static void pins_open(void);
static bool mounted(void);
static struct appstore *store_of(const struct appstore_module *m);
static bool g_pins_down; /* closed for a write: opened again as the store is left */

/* Modules closed while a job kept the store, or while a thread they left behind (threads.c) still
 * runs and may use their RAM (store_close): closed by whoever takes or leaves it next. */
#define LATE_MAX 16
static _Atomic(const void *) g_late[LATE_MAX];

static bool put_late(const void *m) {
	for (unsigned i = 0; i < LATE_MAX; i++) {
		const void *none = NULL;
		if (atomic_compare_exchange_strong(&g_late[i], &none, m))
			return true;
	}
	return false;
}

static bool late(const void *m) {
	for (unsigned i = 0; i < LATE_MAX; i++)
		if (atomic_load(&g_late[i]) == m)
			return true;
	return false;
}

/* Whether M was one of them: only one caller gets true. */
static bool take_late(const void *m) {
	for (unsigned i = 0; i < LATE_MAX; i++) {
		const void *was = m;
		if (atomic_compare_exchange_strong(&g_late[i], &was, NULL))
			return true;
	}
	return false;
}

struct left {
	bool ram, thread;
};

static void look_left(void *ctx, struct appstore *s, const struct appstore_module *m) {
	(void)s;
	struct left *l = ctx;
	l->ram |= m->data_size || m->hot_size;
	l->thread |= module_thread_in(m->code, m->code + m->code_size) != 0;
}

/* A thread may be running, after M's app has closed, that uses RAM which goes with M: the thread
 * was started in M or in a library only M keeps open. With the store locked. */
static bool left_running(const struct appstore_module *m) {
	struct left l = {0};
	appstore_held(store_of(m), m, look_left, &l);
	return l.ram && l.thread;
}

/* With the store locked. */
static void close_late(void) {
	for (unsigned i = 0; i < LATE_MAX; i++) {
		const struct appstore_module *m = atomic_load(&g_late[i]);
		if (m && !left_running(m)) {
			atomic_store(&g_late[i], NULL);
			appstore_close(store_of(m), m);
		}
	}
}

static void unlock(void) {
	if (g_depth == 1)
		close_late();
	if (g_depth == 1 && g_pins_down) {
		g_pins_down = false;
		pins_open();
	}
	if (--g_depth == 0)
		pthread_mutex_unlock(&g_lock);
}

static atomic_bool g_job_running;
static atomic_bool g_job_short; /* a run from memory: the services wait for it */
static pthread_t g_ui;          /* the thread that must not */

/* lock(), unless a job keeps the store for another thread: false then, at once. A service (the
 * player that opens its codecs) waits while the job only loads a package into memory. */
static bool enter(void) {
	if (g_depth && pthread_equal(g_owner, pthread_self())) {
		g_depth++;
		return true;
	}
	while (pthread_mutex_trylock(&g_lock) != 0) {
		if (atomic_load(&g_job_running) &&
		        (!atomic_load(&g_job_short) || pthread_equal(g_ui, pthread_self())))
			return false;
		usleep(1000);
	}
	g_owner = pthread_self();
	g_depth = 1;
	close_late();
	return true;
}

static uint32_t up(uint32_t v, uint32_t a) {
	return (v + a - 1) & ~(a - 1);
}

/* --- The installed packages and those in memory together ---------------------------------------- */

static struct appstore *store_of(const struct appstore_module *m) {
	return g_ram && m >= g_ram->rec && m < g_ram->rec + APPSTORE_MAX ? g_ram : &g_s;
}

/* An installed module or package's files that one in memory stands in for. */
static bool shadowed(const struct appstore_module *m) {
	for (unsigned i = 0; g_ram && i < g_ram->n; i++)
		if (g_ram->live[i] && !strcmp(g_ram->rec[i].name, m->name) &&
		        (g_ram->rec[i].kind == APPSTORE_RESOURCES) == (m->kind == APPSTORE_RESOURCES))
			return true;
	return false;
}

/* Whether there is anything to list: mounts the store if need be. */
static bool any(void) {
	return mounted() || g_ram;
}

static const struct appstore_module *any_at(unsigned index) {
	unsigned n = g_ok ? appstore_count(&g_s) : 0;
	if (!g_ram || !appstore_count(g_ram))
		return index < n ? appstore_at(&g_s, index) : NULL;
	for (unsigned i = 0; i < n; i++) {
		const struct appstore_module *m = appstore_at(&g_s, i);
		if (!shadowed(m) && index-- == 0)
			return m;
	}
	return appstore_at(g_ram, index);
}

static const struct appstore_module *any_find(const char *name) {
	const struct appstore_module *m = g_ram ? appstore_find(g_ram, name) : NULL;
	return m || !mounted() ? m : appstore_find(&g_s, name);
}

/* The store package BUNDLE is in. */
static struct appstore *store_with(const char *bundle) {
	return g_ram && appstore_has_package(g_ram, bundle) ? g_ram : &g_s;
}

/* The programs and apps that run, of both; not those only a thread is left of. */
static unsigned any_running(const struct appstore_module **out, unsigned max) {
	unsigned n = mounted() ? appstore_running(&g_s, out, max) : 0;
	n = n < max ? n : max;
	if (g_ram)
		n += appstore_running(g_ram, out + n, max - n);
	n = n < max ? n : max;
	unsigned kept = 0;
	for (unsigned i = 0; i < n; i++)
		if (!late(out[i]))
			out[kept++] = out[i];
	return kept;
}

/* Whether a module of this name is open in either. */
static bool any_open(const char *name) {
	const struct appstore_module *m = g_ram ? appstore_find(g_ram, name) : NULL;
	if (m && m->opened > 0 && !late(m))
		return true;
	m = g_ok ? appstore_find(&g_s, name) : NULL;
	return m && m->opened > 0 && !late(m);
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

/* --- The records found whole (appstore_env.known) -----------------------------------------------
 *
 * Summing every package took a quarter of the time to the first picture. The records a mounted
 * store has are kept in KNOWN_FILE, and the next start sums only the others. The first erase after
 * it was written removes the file, before the flash changes. Another build sums them all: it may
 * have come with an apps area over the cable. */
#define KNOWN_FILE  FW89_VAR_SETTINGS "/packages"
#define KNOWN_MAGIC 0x31304B50u
#define KNOWN_STACK 12288 /* sieffs writes: 7.7 KB seen on a phone (powerd.c) */
#define KNOWN_AFTER 20 /* s after a start that summed something: not while it goes on */

struct known_record {
	uint32_t addr, seq, crc;
};
struct known {
	uint32_t magic, build, n, sum;
	struct known_record r[APPSTORE_MAX];
};

static pthread_mutex_t g_known_lock = PTHREAD_MUTEX_INITIALIZER; /* the file, and: */
static bool g_known_file;     /* it is there */
static uint32_t g_known_sum;  /* what it holds */
static unsigned g_known_erases;
static struct known *g_known; /* during the mount */

static uint32_t fnv1a(uint32_t h, const void *data, size_t n) {
	const uint8_t *p = data;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

static uint32_t known_sum(const struct known *k) {
	return fnv1a(fnv1a(2166136261u, &k->magic, offsetof(struct known, sum)), k->r,
	        k->n * sizeof(k->r[0]));
}

static bool known_read(const char *path, struct known *k) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, k, sizeof(*k));
	close(fd);
	return n >= (ssize_t)offsetof(struct known, r) && k->magic == KNOWN_MAGIC &&
	       k->n <= APPSTORE_MAX &&
	       n == (ssize_t)(offsetof(struct known, r) + k->n * sizeof(k->r[0])) &&
	       k->sum == known_sum(k);
}

static bool known_valid(const char *tmp, void *ctx) {
	return known_read(tmp, ctx);
}

static uint32_t build_id(void) {
	const char *date, *commit = sdk_port_build(&date);
	return fnv1a(fnv1a(2166136261u, commit, strlen(commit)), date, strlen(date));
}

static void known_load(void) {
	g_known = malloc(sizeof(*g_known));
	if (!g_known)
		return;
	int state = safefile_recover(KNOWN_FILE, known_valid, g_known);
	g_known_file = state >= 0;
	if (g_known_file && known_read(KNOWN_FILE, g_known) && g_known->build == build_id()) {
		g_known_sum = g_known->sum;
		return;
	}
	free(g_known);
	g_known = NULL;
}

static bool known(void *ctx, uint32_t addr, uint32_t seq, uint32_t crc) {
	(void)ctx;
	for (uint32_t i = 0; g_known && i < g_known->n; i++)
		if (g_known->r[i].addr == addr)
			return g_known->r[i].seq == seq && g_known->r[i].crc == crc;
	return false;
}

static void known_erasing(void *ctx) {
	(void)ctx;
	pthread_mutex_lock(&g_known_lock);
	g_known_erases++;
	if (g_known_file) {
		unlink(KNOWN_FILE);
		g_known_file = false;
	}
	pthread_mutex_unlock(&g_known_lock);
}

/* Not on the UI's thread: a write to a nearly full /data takes seconds. */
static void known_save(void) {
	struct known *k = calloc(1, sizeof(*k));
	if (!k)
		return;
	k->magic = KNOWN_MAGIC;
	k->build = build_id();
	lock();
	const struct appstore_module *m;
	for (unsigned i = 0; g_ok && i < APPSTORE_MAX && (m = appstore_at(&g_s, i)) != NULL; i++)
		if (!m->unfinished)
			k->r[k->n++] = (struct known_record){m->addr, m->seq, m->body_crc};
	unsigned erases = g_known_erases;
	unlock();
	k->sum = known_sum(k);
	pthread_mutex_lock(&g_known_lock);
	if (erases == g_known_erases && (!g_known_file || g_known_sum != k->sum) &&
	        safefile_mkdirs(FW89_VAR_SETTINGS) == 0) {
		g_known_file = true;
		g_known_sum = k->sum;
		int ret = safefile_replace(KNOWN_FILE, k, offsetof(struct known, r) + k->n * sizeof(k->r[0]));
		if (ret)
			syslog(LOG_WARNING, "store: %s not written: %d\n", KNOWN_FILE, ret);
		else
			syslog(LOG_INFO, "store: %lu records listed\n", (unsigned long)k->n);
	}
	pthread_mutex_unlock(&g_known_lock);
	free(k);
}

static void *known_later(void *arg) {
	(void)arg;
	sleep(KNOWN_AFTER);
	known_save();
	return NULL;
}

/* --- A relink's files (appstore_env.keep) -------------------------------------------------------
 *
 * On /data, never the card: a card that is out at the next start would leave a block erased. */
static const char *const g_kept_files[APPSTORE_FILES] = {
        FW89_VAR_SETTINGS "/packages.words", FW89_VAR_SETTINGS "/packages.block"};

static int kept_write(void *ctx, int file, const void *data, size_t len) {
	(void)ctx;
	if (!len)
		return unlink(g_kept_files[file]) && errno != ENOENT ? -errno : 0;
	int ret = safefile_mkdirs(FW89_VAR_SETTINGS);
	return ret ? ret : safefile_replace(g_kept_files[file], data, len);
}

/* A .tmp without its file, even a whole one: the store hadn't gone on from it. */
static bool kept_valid(const char *tmp, void *ctx) {
	(void)tmp, (void)ctx;
	return false;
}

static int kept_read(void *ctx, int file, void **data, size_t *len) {
	(void)ctx;
	struct stat st;
	int fd = safefile_open(g_kept_files[file], kept_valid, NULL);
	if (fd < 0)
		return fd;
	int ret = fstat(fd, &st) ? -errno : 0;
	*len = ret ? 0 : (size_t)st.st_size;
	void *buf = *len ? malloc(*len) : NULL;
	if (*len && !buf)
		ret = -ENOMEM;
	else if (!ret && read(fd, buf, *len) != (ssize_t)*len)
		ret = -EIO;
	close(fd);
	if (ret)
		free(buf);
	else
		*data = buf;
	return ret;
}

/* The package that is written while it arrives (stream_job()), while only a part of it may be there. */
#define PARTIAL_FILE FW89_VAR_SETTINGS "/packages.partial"

static void partial_begin(const char *bundle) {
	int ret = safefile_mkdirs(FW89_VAR_SETTINGS);
	if (!ret)
		ret = safefile_replace(PARTIAL_FILE, bundle, strlen(bundle));
	if (ret)
		syslog(LOG_WARNING, "store: a cut of power may leave a part of %s: %d\n", bundle, ret);
}

/* A part of a package must not pass for the whole. */
static void partial_remove(const char *bundle) {
	char why[128] = "";
	int ret = appstore_uninstall_package(&g_s, bundle, why, sizeof(why));
	if (ret != -ENOENT)
		syslog(LOG_WARNING, "store: %s was installed in part: %s\n", bundle, why);
	if (ret != -EIO) /* a library that others use stays */
		unlink(PARTIAL_FILE);
}

static void partial_recover(void) {
	char bundle[APPSTORE_NAME_MAX + 1];
	int fd = safefile_open(PARTIAL_FILE, kept_valid, NULL);
	if (fd < 0)
		return;
	ssize_t n = read(fd, bundle, sizeof(bundle) - 1);
	close(fd);
	if (n <= 0)
		return;
	bundle[n] = 0;
	partial_remove(bundle);
}

/* The free space that stale M needs, with what the file system adds. */
static uint32_t relink_room(const struct appstore_module *m) {
	uint32_t n = appstore_relink_needs(store_of(m), m);
	return n + n / 8;
}

static int flash_erase(void *ctx, uint32_t addr) {
	(void)ctx;
	uint64_t t0 = cpu_time_us();
	int ret = apps_area_erase(addr);
	g_flash_us += cpu_time_us() - t0;
	return ret;
}

static int flash_blank(void *ctx, uint32_t addr) {
	(void)ctx;
	return apps_area_blank(addr);
}

static int resolve_core(void *ctx, const char *name, int kind, struct elfload_symbol *out) {
	(void)ctx;
	return module_resolve_core(name, (kind & ~APPSTORE_FIRMWARE) == FW89_MODULE_CONSOLE,
	        kind & APPSTORE_FIRMWARE, out);
}

static uint32_t g_core_salt; /* store_relink_test's stand-in for a new image */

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
	if (g_ram)
		memset(&g_ram->work, 0, sizeof(g_ram->work));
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

static void fill_data(void *mem, uint32_t size, const void *init, uint32_t init_len) {
	memcpy(mem, init, init_len);
	memset((uint8_t *)mem + init_len, 0, size - init_len);
}

/* At the address it runs at: the cache is by that address. */
static void reset_data(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	(void)ctx;
	fill_data((void *)(uintptr_t)va, size, init, init_len);
}

static int map_data_timed(uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	size = up(size, MEMPROT_PAGE);
	uint8_t *mem = memalign(MEMPROT_PAGE, size);
	if (!mem)
		return -ENOMEM;
	fill_data(mem, size, init, init_len);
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

/* Whether some record is of package NAME. */
static bool is_package(const char *name) {
	return appstore_has_package(store_with(name), name);
}

static struct made g_made; /* for the sizes /app lists, the store held */

static int made_open(const struct appstore_module *m, const char *bundle, struct made *d) {
	d->pkg = !m;
	int ret = m ? appstore_elf_open(store_of(m), m, &d->u.e)
	            : appstore_pkg_open(store_with(bundle), bundle, &d->u.p);
	d->size = ret ? 0 : d->pkg ? d->u.p.size : d->u.e.size;
	return ret;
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
	if (!strncmp(path, "packages/", 9) && !strcmp(dot, ".pkg89"))
		return is_package(bundle);
	char dir[4];
	if (slash - path != 3)
		return false;
	memcpy(dir, path, 3);
	dir[3] = 0;
	if (strcmp(dot, strcmp(dir, "lib") ? ".elf" : ".so"))
		return false;
	*m = any_find(bundle);
	return *m && listed_in(*m, dir);
}

static int fs_list(const char *dir, unsigned index, struct appfs_entry *out) {
	if (!any())
		return -ENOENT;
	memset(out, 0, sizeof(*out));
	if (!strncmp(dir, "share/", 6)) {
		const struct appstore_module *m = NULL;
		const struct appstore_module *r;
		for (unsigned i = 0; !m && (r = any_at(i)) != NULL; i++) {
			if (r->kind == FW89_STORE_FILES && !strcmp(r->name, dir + 6))
				m = r;
		}
		const uint8_t *bytes;
		uint32_t len;
		const char *name = m ? appstore_resource_at(store_of(m), m, index, &bytes, &len) : NULL;
		if (!name)
			return -ENOENT;
		snprintf(out->name, sizeof(out->name), "%s", name);
		out->size = len;
		out->data = bytes;
		return 0;
	}
	if (!strcmp(dir, "packages")) {
		const char *bundle;
		unsigned k = 0;
		for (unsigned i = 0; (bundle = g_ok ? appstore_package_at(&g_s, i) : NULL) != NULL; i++)
			if (store_with(bundle) == &g_s && k++ == index)
				break;
		if (!bundle && g_ram)
			bundle = appstore_package_at(g_ram, index - k);
		if (!bundle)
			return -ENOENT;
		snprintf(out->name, sizeof(out->name), "%s.pkg89", bundle);
		out->size = made_open(NULL, bundle, &g_made) ? 0 : g_made.size;
		return 0;
	}
	unsigned k = 0;
	const struct appstore_module *m;
	for (unsigned i = 0; (m = any_at(i)) != NULL; i++) {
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
	if (!any())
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
		const uint8_t *bytes = g_ram ? appstore_resource(g_ram, bundle, slash + 1, &len) : NULL;
		if (!bytes && g_ok)
			bytes = appstore_resource(&g_s, bundle, slash + 1, &len);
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

/* A made file's bytes (platform/appfs.h): the store is held for one piece at a time. Once its
 * records have moved, what is left doesn't fit what was read: the modules in a package are linked
 * to their place. Every further read then fails. */
static int fs_read(const char *path, void **state, uint32_t off, void *buf, uint32_t len) {
	struct made *d = *state;
	if (len > 16384)
		len = 16384;
	if (!d && !(d = *state = calloc(1, sizeof(*d))))
		return -ENOMEM;
	for (;;) {
		if (!enter())
			return -EBUSY;
		const struct appstore_module *m;
		char bundle[APPSTORE_NAME_MAX + 1];
		if (!any() || !made_from(path, &m, bundle) || (d->size && d->pkg != !m)) {
			unlock();
			return -EIO;
		}
		bool pkg = !m;
		struct appstore *s = pkg ? store_with(bundle) : store_of(m);
		if (!d->size ? made_open(m, bundle, d) != 0
		             : !(pkg ? appstore_pkg_check(s, &d->u.p)
		                     : appstore_elf_check(s, &d->u.e, m->name))) {
			unlock();
			return -EIO;
		}
		if (off >= d->size) {
			unlock();
			return 0;
		}
		int more = pkg ? appstore_pkg_sum(s, &d->u.p, off, 32 * 1024) : 0;
		if (more > 0) {
			unlock();
			continue;
		}
		uint32_t n = more < 0 ? 0
		           : pkg      ? appstore_pkg_read(s, &d->u.p, off, buf, len)
		                      : appstore_elf_read(s, &d->u.e, off, buf, len);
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
	syslog(LOG_INFO, "store: %u records summed\n", g_s.summed);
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
		const struct appstore_module *m = any_find(p->library);
		if (g_pins[i].m || !m || m->kind != FW89_MODULE_LIBRARY || m->state != APPSTORE_READY ||
		        appstore_open(store_of(m), m))
			continue;
		int ret = 0;
		for (unsigned k = 0; !ret && k < p->count; k++) {
			uint32_t addr = 0;
			ret = appstore_export(store_of(m), m, p->names[k], &addr);
			p->addrs[k] = ret ? NULL : (void *)(uintptr_t)addr;
			if (p->count == 1 && p->fallback) {
				p->addrs[1] = NULL;
				if (ret) {
					ret = appstore_export(store_of(m), m, p->fallback, &addr);
					if (!ret)
						p->addrs[1] = (void *)(uintptr_t)addr;
				}
			}
		}
		if (ret) {
			syslog(LOG_WARNING, "store: %s exports not all of the pinned names\n", p->library);
			appstore_close(store_of(m), m);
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
			appstore_close(store_of(g_pins[i].m), g_pins[i].m);
			g_pins[i].m = NULL;
		}
	g_pins_down = true;
}

int fw89_store_pin(const struct fw89_store_pin *pin) {
	lock();
	int ret = g_npins < FW89_STORE_PINS ? 0 : -ENOSPC;
	if (!ret) {
		g_pins[g_npins++].p = pin;
		if (any())
			pins_open();
	}
	unlock();
	return ret;
}

static void relink_now(const bool *skip) {
	pins_close();
	uint32_t t0 = now_ms(), bytes;
	memset(&g_s.work, 0, sizeof(g_s.work));
	g_flash_us = 0;
	atomic_store(&g_relink_total, appstore_stale(&g_s, &bytes));
	atomic_store(&g_relink_bytes, bytes);
	atomic_store(&g_relink_done, 0);
	atomic_store(&g_pr.programmed, 0);
	if (appstore_relink_except(&g_s, skip))
		syslog(LOG_WARNING, "store: %s\n", g_s.error);
	mount_said(t0);
}

#define RAM_WINDOW (MEMPROT_WINDOW_START + WINDOW_HALF + WINDOW_HALF / 2)

static struct appstore_env store_env(void) {
	snprintf(g_core_version, sizeof(g_core_version), "%d.%d", FW89_SDK_VERSION_MAJOR,
	        FW89_SDK_VERSION_MINOR);
	return (struct appstore_env){.core_version = g_core_version,
	        .core_id = APPSTORE_CORE + g_core_salt,
	        .resolve_core = resolve_core,
	        .abi = g_abi,
	        .abi_count = module_abi(g_abi, sizeof(g_abi) / sizeof(g_abi[0])),
	        .data_window = MEMPROT_WINDOW_START,
	        .data_window_size = WINDOW_HALF,
	        .hot_window = MEMPROT_WINDOW_START + WINDOW_HALF,
	        .hot_window_size = RAM_WINDOW - MEMPROT_WINDOW_START - WINDOW_HALF,
	        .in_use = in_use,
	        .map_data = map_data,
	        .reset_data = reset_data,
	        .map_hot = map_hot,
	        .unmap = unmap,
	        .progress = progress,
	        .step = lib_step,
	        .relinking = relinking,
	        .keep = kept_write,
	        .kept = kept_read,
	        .known = known,
	        .erasing = known_erasing};
}

static uint32_t ram_grab(void *ctx, uint32_t size) {
	(void)ctx;
	struct mallinfo mi = mallinfo();
	if (size > (size_t)mi.fordblks || (size_t)mi.fordblks - size < PKG_RAM_RESERVE)
		return 0;
	return (uint32_t)(uintptr_t)memalign(APPSTORE_PAGE, size);
}

static void ram_seal(void *ctx, uint32_t addr, uint32_t size) {
	(void)ctx;
	memprot_sync_code((void *)(uintptr_t)addr, size);
	/* Without a page table left it runs as well, only unprotected. */
	if (memprot_set((void *)(uintptr_t)addr, size, MEMPROT_RO))
		syslog(LOG_WARNING, "store: no page table to protect %08lx\n", (unsigned long)addr);
}

static void ram_drop(void *ctx, uint32_t addr, uint32_t size) {
	(void)ctx;
	memprot_set((void *)(uintptr_t)addr, size, MEMPROT_RW);
	free((void *)(uintptr_t)addr);
}

static void app_register(void);

/* The store in memory, made at the first package run from its file. */
static struct appstore *ram_store(void) {
	if (g_ram)
		return g_ram;
	struct appstore *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	bool installed = mounted();
	struct appstore_flash fl = {.map = flash_map};
	struct appstore_env env = store_env();
	env.data_window = RAM_WINDOW;
	env.data_window_size = MEMPROT_WINDOW_END - RAM_WINDOW;
	env.grab = ram_grab;
	env.seal = ram_seal;
	env.drop = ram_drop;
	env.outer = installed ? &g_s : NULL;
	env.relinking = NULL;
	if (appstore_mount(s, &fl, &env, false)) {
		free(s);
		return NULL;
	}
	g_ram = s;
	app_register();
	return s;
}

static void app_register(void) {
	static bool registered;
	if (!registered)
		appfs_register(&g_fs);
	registered = true;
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
	struct appstore_flash fl = {.flashed_to = apps_area_flashed_end(),
	        .map = flash_map,
	        .program = flash_program,
	        .erase = flash_erase,
	        .blank = flash_blank};
	for (unsigned i = 0; i < n && fl.nspans < APPSTORE_MAX_SPANS; i++)
		fl.span[fl.nspans++] =
		        (struct appstore_span){p[i].start, p[i].size, p[i].block, !p[i].writable};
	struct appstore_env env = store_env();
	uint32_t t0 = now_ms(), stale_bytes;
	g_flash_us = 0;
	known_load();
	int ret = appstore_mount(&g_s, &fl, &env, false);
	free(g_known);
	g_known = NULL;
	if (ret) {
		syslog(LOG_ERR, "store: mount failed: %s\n", g_s.error);
		return false;
	}
	g_ok = true;
	if (g_s.unfinished)
		syslog(LOG_WARNING, "store: the relink at %08lx was cut short\n",
		        (unsigned long)g_s.unfinished);
	partial_recover();
	if (!g_defer_relink || !appstore_stale(&g_s, &stale_bytes)) {
		appstore_relink(&g_s);
		mount_said(t0);
	}
	app_register();
	return true;
}

/* Installed libraries the image itself holds (core_library_open), by what holds them: a store
 * job stops that after closing the apps (D111). */
enum { HOLD_AUDIO, HOLD_VIDEO, HOLD_JAVA, HOLD_SSH, HOLDS };
static const char *const g_hold_keys[HOLDS] = {"store.stop_audio", "store.stop_video",
        "store.stop_java", "store.stop_ssh"};
/* One handle per open, even when both audio and video have vorbisdec open. */
#define HELD_MAX 12
static struct library_hold {
	const struct appstore_module *m;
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
 * which keeps the store from writing while it is in use, and its exports looked up by name.
 * 0, -ENOPKG (not installed), -EBUSY (the store is writing), -ENOMEM, or -ENOEXEC: installed, but
 * not for this image. */
static int core_library_open(int by, const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	if (!enter())
		return -EBUSY;
	unsigned slot = 0;
	while (slot < HELD_MAX && g_held[slot].m)
		slot++;
	if (slot == HELD_MAX) {
		unlock();
		return -ENOMEM;
	}
	const struct appstore_module *m = any_find(name);
	int ret = !m                               ? -ENOPKG
	          : m->kind != FW89_MODULE_LIBRARY  ? -ENOEXEC
	          : m->state != APPSTORE_READY      ? -ENOEXEC
	                                            : appstore_open(store_of(m), m);
	if (ret && ret != -ENOPKG && ret != -ENOMEM) {
		syslog(LOG_WARNING, "store: library %s doesn't open: %d\n", name, ret);
		ret = -ENOEXEC;
	}
	for (unsigned i = 0; !ret && i < n; i++) {
		uint32_t addr;
		ret = appstore_export(store_of(m), m, names[i], &addr);
		if (ret) {
			ret = -ENOEXEC;
			syslog(LOG_WARNING, "store: %s exports no %s\n", name, names[i]);
			appstore_close(store_of(m), m);
		} else
			addrs[i] = (void *)(uintptr_t)addr;
	}
	if (!ret) {
#ifdef FW89_CODEC_LIBRARIES
		/* Older packages have no hooks. Bind before publishing the first handle. */
		if (m->opened == 1) {
			uint32_t addr;
			if (!strcmp(name, "codecs") &&
			        !appstore_export(store_of(m), m, "codec_set_pitch", &addr))
				((void (*)(amr_pitch_fn *))(uintptr_t)addr)(dsp_amr_pitch);
			if (!strcmp(name, "aacenc") &&
			        !appstore_export(store_of(m), m, "codec_set_corr", &addr))
				((void (*)(aac_corr_fn *))(uintptr_t)addr)(dsp_aac_correlate);
		}
#endif
		g_held[slot] = (struct library_hold){m, by};
		*handle = &g_held[slot];
		if (m->opened == 1)
			syslog(LOG_INFO, "store: library %s opened at %08lx, code %lu bytes, in RAM %08lx %lu bytes\n",
			        name, (unsigned long)m->code, (unsigned long)m->code_size,
			        (unsigned long)m->hot_va, (unsigned long)m->hot_size);
	}
	unlock();
	return ret;
}

static void core_library_close(const void *handle) {
	struct library_hold *hold = (struct library_hold *)handle;
	lock();
	appstore_close(store_of(hold->m), hold->m);
	hold->m = NULL;
	unlock();
}

static int audio_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_AUDIO, name, names, n, addrs, handle);
}

static void *audio_library_lookup(const void *handle, const char *name) {
	uint32_t addr;
	lock();
	const struct appstore_module *m = ((const struct library_hold *)handle)->m;
	int ret = appstore_export(store_of(m), m, name, &addr);
	unlock();
	return ret ? NULL : (void *)(uintptr_t)addr;
}

static int video_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_VIDEO, name, names, n, addrs, handle);
}

static int java_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_JAVA, name, names, n, addrs, handle);
}

#ifdef FW89_BLUETOOTH
static int ssh_library_open(const char *name, const char *const *names, unsigned n,
        void **addrs, const void **handle) {
	return core_library_open(HOLD_SSH, name, names, n, addrs, handle);
}

static const struct bluetooth_library_ops g_ssh_libs = {ssh_library_open, core_library_close};
#endif
static const struct video_library_ops g_video_libs = {video_library_open, core_library_close};
static const struct dec_library_ops g_dec_libs = {
        audio_library_open, core_library_close, audio_library_lookup};
static const struct java_library_ops g_java_libs = {java_library_open, core_library_close};

int fw89_store_start(void) {
	uint32_t bytes;
	g_ui = pthread_self();
	lock();
	g_defer_relink = true;
	int stale = mounted() ? (int)appstore_stale(&g_s, &bytes) : 0;
	g_defer_relink = false;
	bool save = g_ok && g_s.summed;
	unlock();
	pthread_t later;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, KNOWN_STACK);
	if (save && !pthread_create(&later, &attr, known_later, NULL)) {
		pthread_setname_np(later, "packages");
		pthread_detach(later);
	}
	pthread_attr_destroy(&attr);
	video_set_library_ops(&g_video_libs);
	dec_set_library_ops(&g_dec_libs);
#ifdef FW89_CODEC_LIBRARIES
	aacenc_set_library_ops(&g_dec_libs);
#endif
	java_set_library_ops(&g_java_libs);
#ifdef FW89_BLUETOOTH
	bluetooth_set_library_ops(&g_ssh_libs);
#endif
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
	int n = 0;
	if (any()) {
		if (g_ram)
			n = (int)appstore_count(g_ram);
		for (unsigned i = 0; g_ok && i < g_s.n; i++)
			if (g_s.live[i] && !shadowed(&g_s.rec[i]))
				n++;
	}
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

/* Use the same title module as fw89pkg.py and the package exporter. */
static const char *package_title(const char *bundle) {
	const struct appstore_module *library = NULL, *m;
	for (unsigned i = 0; (m = any_at(i)) != NULL; i++) {
		if (m->kind == FW89_STORE_FILES || strcmp(m->bundle, bundle))
			continue;
		if (m->kind != FW89_MODULE_LIBRARY)
			return module_title(m);
		if (!library || !strcmp(m->name, bundle))
			library = m;
	}
	return library ? module_title(library) : NULL;
}

/* The icon in app M's definition, which its entry names. */
static uint16_t module_icon(const struct appstore_module *m) {
	uint32_t at = 0;
	uint16_t icon;
	if (m->kind != FW89_MODULE_UI)
		return FW89_ICON_NONE;
	if (m->entry >= m->code && m->entry - m->code < m->code_size)
		at = m->code_size - (m->entry - m->code) >= sizeof(struct fw89_app_definition) ? m->entry : 0;
	else if (m->entry >= m->data_va && m->entry - m->data_va < m->data_init)
		at = m->data_init - (m->entry - m->data_va) >= sizeof(struct fw89_app_definition)
		             ? m->data + (m->entry - m->data_va)
		             : 0;
	if (!at)
		return FW89_ICON_NONE;
	memcpy(&icon, (const uint8_t *)(uintptr_t)at + offsetof(struct fw89_app_definition, icon), sizeof(icon));
	return (icon & 0x3FF) < FW89_ICON_COUNT ? icon & 0x3FF : FW89_ICON_NONE;
}

/* The firmware's apps with a place of their own, and apps that only open files. */
static bool module_hidden(const struct appstore_module *m) {
	return m->kind == FW89_MODULE_UI &&
               (appstore_manifest(m, "hidden", 0) || appstore_manifest(m, "launcher", 0));
}

/* A library that the firmware itself opens: a pinned one, or one opened by name, from the codecs
 * package by audiod (services/audiod: decoder/src/dec_library.c, encoder/src/library.c) and
 * "ffmpeg-extra" for some videos (services/video/src/ff.c), "ssh" for the SSH server
 * (services/bluetooth/src/ssh_library.c). */
static bool module_system(const struct appstore_module *m) {
	static const char *const by_name[] = {
	        "codecs", "vorbisdec", "flacdec", "aacdec", "mp3dec", "aacenc", "ffmpeg-extra", "ssh"};
	if (m->kind != FW89_MODULE_LIBRARY)
		return false;
	for (unsigned i = 0; i < sizeof(by_name) / sizeof(by_name[0]); i++)
		if (!strcmp(m->name, by_name[i]))
			return true;
	for (unsigned i = 0; i < g_npins; i++)
		if (!strcmp(m->name, g_pins[i].p->library))
			return true;
	return false;
}

int fw89_store_item(int index, struct fw89_store_item *out) {
	if (!enter())
		return -ENOENT;
	const struct appstore_module *m =
	        any() && index >= 0 ? any_at((unsigned)index) : NULL;
	static char room[32];
	if (m && m->state == APPSTORE_STALE)
		fw89_format_size(room, sizeof(room), relink_room(m));
	if (m)
		*out = (struct fw89_store_item){.name = m->name,
		        .title = m->kind == FW89_STORE_FILES ? package_title(m->bundle) : module_title(m),
		        .version = m->version,
		        .bundle = m->bundle,
		        .missing = m->state == APPSTORE_STALE ? room : m->missing,
		        .kind = m->kind,
		        .state = m->state,
		        .icon = module_icon(m),
		        .hidden = module_hidden(m),
		        .launcher = m->kind == FW89_MODULE_UI && appstore_manifest(m, "launcher", 0),
		        .system = module_system(m),
		        .size = m->size,
		        .code_size = m->code_size,
		        .hot_size = m->hot_size,
		        .data_size = m->data_size,
		        .files = m->kind == FW89_STORE_FILES ? m->res_count : 0,
		        .open = m->opened > 0,
		        .memory = store_of(m) == g_ram,
		        .flasher_only = store_of(m) == &g_s && flasher_only(m->addr)};
	unlock();
	return m ? 0 : -ENOENT;
}

bool fw89_store_widgets(fw89_widget_visitor visit) {
	if (!enter())
		return false;
	if (any() && g_ok) {
		for (unsigned i = 0; i < appstore_count(&g_s); i++) {
			const struct appstore_module *m = appstore_at(&g_s, i);
			if (m->kind != FW89_MODULE_UI || m->state != APPSTORE_READY)
				continue;
			for (unsigned j = 0; j < 8; j++) {
				const char *r = appstore_manifest(m, "widget", j);
				if (!r)
					break;
				visit(m->name, r, module_icon(m));
			}
		}
	}
	unlock();
	return true;
}

bool fw89_store_handler(const char *ext, char *name, size_t len) {
	if (!*ext || strlen(ext) > 31 || !enter())
		return false;
	const struct appstore_module *m, *best = NULL;
	for (unsigned i = 0; any() && (m = any_at(i)); i++) {
		if (m->kind != FW89_MODULE_UI || m->state != APPSTORE_READY ||
		        appstore_manifest(m, "launcher", 0) || (best && strcmp(m->name, best->name) >= 0))
			continue;
		const char *decl;
		for (unsigned k = 0; (decl = appstore_manifest(m, "extension", k)); k++)
			if (!strcasecmp(decl, ext)) {
				best = m;
				break;
			}
	}
	bool found = best && strlen(best->name) < len;
	if (found)
		strcpy(name, best->name);
	unlock();
	return found;
}

bool fw89_store_has(const char *name) {
	if (!enter())
		return true;
	const struct appstore_module *m = any() ? any_find(name) : NULL;
	unlock();
	return m && m->kind != FW89_STORE_FILES;
}

int fw89_store_find(const char *name) {
	char buf[APPSTORE_NAME_MAX + 1];
	name = bare_name(name, buf, sizeof(buf));
	if (!enter())
		return -ENOENT;
	int found = -ENOENT;
	const struct appstore_module *m;
	for (unsigned i = 0; any() && (m = any_at(i)) != NULL; i++) {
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
	        any() && index >= 0 ? any_at((unsigned)index) : NULL;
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

int fw89_store_library(int index, unsigned k, char *name, size_t len) {
	if (!enter())
		return 0;
	const struct appstore_module *m = any() && index >= 0 ? any_at((unsigned)index) : NULL;
	const char *r = NULL;
	for (unsigned pass = 0; m && !r && pass < 2; pass++)
		for (unsigned i = 0; (r = appstore_manifest(m, pass ? "uses" : "requires", i)) != NULL; i++)
			if (k-- == 0)
				break;
	if (r)
		snprintf(name, len, "%.*s", (int)strcspn(r, ">"), r);
	unlock();
	return r != NULL;
}

void fw89_store_space(uint32_t *free_bytes, uint32_t *total) {
	*free_bytes = *total = 0;
	if (!enter())
		return;
	if (mounted())
		appstore_space(&g_s, free_bytes, total);
	unlock();
}

#define JOB_STACK    16384

/* What a .pkg89's manifest says. */
struct pkg_head {
	char name[APPSTORE_NAME_MAX + 1], title[64];
	uint32_t size;     /* in the apps area, or 0 */
	bool app, library; /* it has a program or an app; it has only libraries */
	bool packages;     /* it is a collection of packages */
};

static struct {
	pthread_t thread;
	bool started; /* not yet collected */
	bool upgrade, streamed;
	atomic_bool ended;
	int kind, ret;
	struct fw89_download_buffer ram;
	struct pkg_head head; /* of the package to install or run */
	char launcher[APPSTORE_NAME_MAX + 1]; /* installed by this job, never a file preview */
	char arg[512], name[APPSTORE_NAME_MAX + 1]; /* arg: as long as Files' paths */
	char why[FW89_STORE_TEXT_SIZE];
} g_job;

/* The last FW89_STORE_JOB_RUN's program or app, "" when it had only libraries. */
static char g_ran[APPSTORE_NAME_MAX + 1];
static int g_ran_kind;

static bool g_broke; /* the last install has cost the app that it was to update */

#define CLOSE_MAX 40 /* over the UI's APP_MAX: every app and program that can run */

/* --- Install and uninstall --------------------------------------------------------------------- */

/* Whether updates leave out package BUNDLE. The job's work stands when that can't be saved. */
static void note_omitted(const char *bundle, bool omit) {
	int ret = sdk_preference(bundle, omit);
	if (ret)
		syslog(LOG_WARNING, "store: %s is not noted as %s (%d)\n", bundle,
		        omit ? "uninstalled" : "installed", ret);
}

/* module_say() with the title of the installed module or package NAME, if it has one. */
static void say_title(
        char *why, size_t len, const char *key, const char *name, const char *detail) {
	char title[64];
	module_say(why, len, key, fw89_store_title(name, title, sizeof(title)) ? name : title, 0, detail);
}

/* A line for the user from the store's outcome for NAME, which isn't installed yet if it has a TITLE. */
static int outcome(int ret, const char *name, const char *title, const char *detail, bool upgrade,
        char *why, size_t len) {
	const char *key = "store.failed";
	if (ret && g_broke) {
		key = "store.broke";
	} else if (!ret) {
		const struct appstore_module *m = appstore_find(&g_s, name);
		bool waiting = m && m->state == APPSTORE_WAITING;
		if (upgrade)
			key = waiting ? "store.updated_waiting" : "store.updated";
		else
			key = waiting ? "store.waiting" : "store.installed";
		detail = m ? m->missing : "";
	} else if (ret == -ENOSPC) {
		key = "store.no_space"; /* without the free space, which may be more, in pieces */
		syslog(LOG_WARNING, "store: %s: %s\n", name, g_s.error);
		for (unsigned i = 0; i < g_s.n; i++) {
			const struct appstore_module *m = &g_s.rec[i];
			if (g_s.live[i] || g_s.tomb[i])
				syslog(LOG_INFO, "store: at %08lx %lu KiB %s %s%s\n", (unsigned long)m->addr,
				        (unsigned long)(m->size / 1024), m->name, appstore_state_name(m->state),
				        g_s.tomb[i] ? " tombstone" : in_use(NULL, m) ? " in use" : "");
		}
	} else if (ret == -ENOEXEC) {
		key = "program.not_module";
	} else if (ret == -ENOSYS) {
		key = "program.needs_newer";
	} else if (ret == -ENOENT && *detail) {
		key = "store.other_version";
	}
	if (ret && !*detail)
		detail = reason(ret);
	module_say(why, len, key, name, 0, detail);
	syslog(ret ? LOG_WARNING : LOG_INFO, "store: %s (%d)%s%s\n", why, ret, ret ? " " : "",
	        ret ? detail : "");
	say_title(why, len, key, *title ? title : name, detail);
	return ret;
}

/* After a write to the apps area: the packages in memory that use its libraries follow them. */
static void ram_relink(void) {
	if (g_ram)
		appstore_relink(g_ram);
}

static bool refuse_writes(char *why, size_t len) {
	if (!mounted()) {
		module_say(why, len, "store.no_area", "", 0, NULL);
		return true;
	}
	const struct appstore_module *busy = open_one();
	if (busy) {
		say_title(why, len, "store.close_first", busy->name, NULL);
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

static bool is_share(const char *name) {
	return !strncmp(name, "share/", 6) && name[6] && name[strlen(name) - 1] != '/';
}

/* What a member of a .pkg89 is; a resource can have any name. */
static bool is_module(const char *name) {
	return (!strncmp(name, "modules/", 8) && ends_with(name, ".bin")) ||
	       (is_module_file(name) && !is_share(name));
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

/* What install_zip makes of one: the bundle it is, the last module it installed, and why not. */
struct installing {
	struct appstore *to;
	const struct source *from; /* in memory: where a library it needs may be */
	char bundle[APPSTORE_NAME_MAX + 1], last[APPSTORE_NAME_MAX + 1], msg[160];
};

/* RET of reading member NAME (NULL: the list of members), said in IN when the package is damaged. */
static int member_ret(struct installing *in, const char *name, int ret) {
	if (ret == -EBADMSG)
		snprintf(in->msg, sizeof(in->msg), "%s: %s", fw89_tr("store.damaged"), name);
	else if (ret == -EINVAL)
		snprintf(in->msg, sizeof(in->msg), "%s", fw89_tr("store.damaged"));
	return ret;
}

/* Validate the outer manifest before touching a collection or its first
 * library. Each module also carries its own bounds through exports and moves. */
static int package_limits(const uint8_t *data, uint32_t size, struct installing *in) {
	static const char format[] = "fw89-package=2\n";
	if (size < sizeof(format) - 1 || memcmp(data, format, sizeof(format) - 1) ||
	        memchr(data, 0, size))
		return -ENOEXEC;
	bool named = false;
	for (uint32_t i = sizeof(format) - 1; i < size;) {
		uint32_t end = i;
		while (end < size && data[end] != '\n')
			end++;
		uint32_t n = end - i;
		const char *line = (const char *)data + i;
		if (n >= 13 && !memcmp(line, "fw89-package=", 13))
			return -ENOEXEC;
		if (n >= 5 && !memcmp(line, "name=", 5)) {
			if (named || n == 5 || n - 5 > APPSTORE_NAME_MAX)
				return -ENOEXEC;
			memcpy(in->bundle, line + 5, n - 5);
			in->bundle[n - 5] = 0;
			if (strspn(in->bundle, "abcdefghijklmnopqrstuvwxyz0123456789._-") != n - 5)
				return -ENOEXEC;
			named = true;
		}
		if (n >= 8 && (!memcmp(line, "sdk-min=", 8) || !memcmp(line, "sdk-max=", 8))) {
			char bound[16];
			if (n <= 8 || n - 8 >= sizeof(bound))
				return -ENOEXEC;
			memcpy(bound, line + 8, n - 8);
			bound[n - 8] = 0;
			if (strspn(bound, "0123456789.") != n - 8)
				return -ENOEXEC;
			int cmp = elfload_version_cmp(g_core_version, bound);
			if (line[5] == 'i' ? cmp < 0 : cmp > 0)
				return -ENOSYS;
		}
		i = end + 1;
	}
	return named ? 0 : -ENOEXEC;
}

/* A .pkg89: every module in it, then its share/ files, as one bundle. One of packages (fw89pkg.py
 * collect) has only .pkg89 members: each is installed as the package it is, and IN ends as the
 * last one's when that fails. */
static int bring_libraries(const uint8_t *elf, size_t len, const struct zip *z,
        struct installing *in);

/* Whether the .pkg89 Z holds packages; its name to IN. Negative for a damaged one. */
static int zip_look(const struct zip *z, struct installing *in, unsigned *nfiles, uint32_t *packed) {
	*nfiles = 0;
	*packed = 0;
	bool seen = false;
	for (uint32_t i = 0, at = 0; i < z->count; i++) {
		struct zip_member m;
		struct zip_data d;
		int ret = zip_next(z, &at, &m);
		if (!ret && !strcmp(m.name, "manifest")) {
			ret = seen || m.usize > 8192 ? -ENOEXEC : zip_read(z, &m, &d);
			if (!ret) {
				ret = package_limits(d.data, m.usize, in);
				seen = true;
				free(d.mem);
			}
		}
		if (ret)
			return member_ret(in, m.name, ret);
		if (is_share(m.name) && strchr(m.name + 6, '/')) {
			snprintf(in->msg, sizeof(in->msg), "%s: files in subfolders aren't supported", m.name);
			return -EINVAL;
		}
		*nfiles += is_share(m.name);
		if (zip_is_package(m.name))
			*packed += m.usize;
	}
	return seen ? 0 : -ENOEXEC;
}

static int install_zip(const struct zip *z, bool inner, struct installing *in) {
	uint32_t packed;
	unsigned done = 0, nfiles;
	struct shares files = {0};
	int ret = zip_look(z, in, &nfiles, &packed);
	if (!ret && packed && inner)
		ret = -ENOEXEC;
	/* The packages still to come, for appstore_replacing. */
	char(*coming)[APPSTORE_NAME_MAX + 1] = NULL;
	unsigned ncoming = 0;
	if (!ret && !inner && in->to == &g_s) {
		coming = calloc(z->count + 1, sizeof(*coming));
		if (!coming)
			ret = -ENOMEM;
		for (uint32_t i = 0, at = 0; !ret && packed && i < z->count; i++) {
			struct zip_member m;
			ret = zip_next(z, &at, &m);
			if (!ret && zip_is_package(m.name))
				stem(m.name, coming[ncoming++], sizeof(coming[0]));
		}
		if (!ret && !packed)
			strcpy(coming[ncoming++], in->bundle);
		if (!ret)
			appstore_replacing(&g_s, coming, ncoming);
	}
	if (!ret && nfiles)
		ret = shares_alloc(&files, nfiles);
	/* For the flash all of it is checked before anything is written; only the packages of a
	 * collection, which can be larger than the free memory, are read again one by one. In memory,
	 * where it wouldn't fit twice, what is there of a damaged package goes again (loaded). */
	struct zip_data *all = NULL;
	if (!ret && !in->from) {
		char bad[PKG_MEMBER_MAX + 1];
		ret = member_ret(in, bad, packed ? zip_check_all(z, bad) : zip_read_all(z, &all, bad));
	}
	if (!ret && packed)
		atomic_store(&g_pr.all, packed);
	for (uint32_t i = 0, at = 0; !ret && i < z->count; i++) {
		struct zip_member m;
		struct zip_data d;
		ret = zip_next(z, &at, &m);
		if (!ret && all) {
			d = all[i];
			all[i].mem = NULL;
		} else if (!ret) {
			if (packed && zip_is_package(m.name)) {
				step_to(-1);
				progress_part(m.usize);
				step_to(ST_READ);
			}
			/* Leave room below a module file for its linked copy if the heap can fit both. */
			void *room = in->from && is_module(m.name) ? malloc(m.usize) : NULL;
			ret = zip_read(z, &m, &d);
			if (room) {
				free(room);
				if (ret == -ENOMEM)
					ret = zip_read(z, &m, &d);
			}
			ret = member_ret(in, m.name, ret);
		}
		if (ret)
			break;
		const uint8_t *data = d.data;
		uint8_t *mem = d.mem;
		const char *name = m.name;
		uint32_t size = m.usize;
		if (packed && zip_is_package(name)) {
			struct installing *sub = calloc(1, sizeof(*sub));
			struct zip one;
			ret = !sub ? -ENOMEM : zip_open(&one, data, size) ? 0 : -ENOEXEC;
			if (!ret) {
				sub->to = in->to;
				stem(name, sub->bundle, sizeof(sub->bundle));
				if (coming)
					appstore_replacing(in->to, coming + done, ncoming - done);
				ret = install_zip(&one, true, sub);
				atomic_store(&g_pr.file, 0); /* never counted twice */
				atomic_fetch_add(&g_pr.before, size);
				syslog(LOG_INFO, "store: package %s (%d)\n", sub->bundle, ret);
				if (ret)
					*in = *sub;
			}
			free(sub);
			done++;
			free(mem);
		} else if (!packed && is_module(name)) {
			if (in->from)
				ret = bring_libraries(data, size, z, in);
			if (!ret && ends_with(name, ".bin")) {
				ret = appstore_binary(in->to, data, size, in->bundle);
				if (ret)
					snprintf(in->msg, sizeof(in->msg), "%s", in->to->error);
			} else if (!ret) {
				ret = appstore_install(in->to, data, size, in->bundle, in->msg, sizeof(in->msg));
			}
			if (!ret) {
				done++;
				snprintf(in->last, sizeof(in->last), "%s", in->to->installed);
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
	zip_free_all(z, all);
	if (!ret && !done && !files.n)
		ret = -ENOEXEC;
	if (ret == -ENAMETOOLONG)
		snprintf(in->msg, sizeof(in->msg), "a file name in it is over %d bytes", PKG_MEMBER_MAX);
	if (!ret && !packed)
		ret = appstore_install_resources(in->to, in->bundle, files.n, files.names, files.datas,
		        files.lens, in->msg, sizeof(in->msg));
	shares_free(&files);
	if (coming)
		appstore_replacing(&g_s, NULL, 0);
	free(coming);
	if (!ret && !packed && in->to == &g_s)
		note_omitted(in->bundle, false);
	/* Installed now: the copy that ran without that has done its work. */
	if (!ret && !packed && in->to == &g_s && g_ram && appstore_has_package(g_ram, in->bundle))
		appstore_uninstall_package(g_ram, in->bundle, NULL, 0);
	return ret;
}

/* Where a package comes from: the .pkg89 at PATH, or package MEMBER of the collection at PATH.
 * A library it needs and nobody has is looked for beside it: in the collection, or as
 * <library>.pkg89 in the same folder. */
struct source {
	const char *path;
	bool collection;
	unsigned depth;
	char missing[APPSTORE_NAME_MAX + 1]; /* a library that isn't beside it either */
	unsigned nloaded;
	char loaded[8][APPSTORE_NAME_MAX + 1]; /* the packages brought along */
};

/* Opens package NAME of SRC (NULL: the file SRC names); zip_close it. A collection stores its
 * packages as they are. */
static int source_open(const struct source *src, const char *name, struct zip *z) {
	size_t size = strlen(src->path) + APPSTORE_NAME_MAX + 8;
	char *path = malloc(size), want[APPSTORE_NAME_MAX + 8];
	struct stat st;
	*z = (struct zip){.fd = -1};
	if (!path)
		return -ENOMEM;
	strcpy(path, src->path);
	snprintf(want, sizeof(want), "%s.pkg89", name ? name : "");
	if (name && !src->collection) {
		char *slash = strrchr(path, '/');
		strcpy(slash ? slash + 1 : path, want);
	}
	int fd = open(path, O_RDONLY), ret = fd < 0 ? -errno : 0;
	free(path);
	if (ret)
		return ret;
	if (fstat(fd, &st) < 0) {
		ret = -errno;
		close(fd);
		return ret;
	}
	ret = zip_open_file(z, fd, 0, (uint32_t)st.st_size);
	z->read = &g_pr.read;
	if (ret || !name || !src->collection)
		return ret;
	struct zip all = *z;
	struct zip_member m;
	uint32_t at = 0, i = 0;
	while (!ret && i++ < all.count) {
		ret = zip_next(&all, &at, &m);
		if (!ret && !strcmp(m.name, want))
			break;
	}
	free(all.dir);
	z->dir = NULL;
	if (ret || i > all.count)
		return ret ? ret : -ENOENT;
	if (m.method)
		return -ENOTSUP;
	ret = zip_open_file(z, fd, m.at, m.csize);
	z->read = &g_pr.read;
	return ret;
}

/* TITLE: what the message calls it if it fails, or "" for the installed one's. */
static int package_outcome(int ret, const struct installing *in, bool upgrade, const char *title,
        char *why, size_t len, char *launcher);

static int install_pkg(const char *path, const struct fw89_download_buffer *ram, bool upgrade,
        const char *title, char *why, size_t len, char *launcher) {
	struct installing in = {.to = &g_s};
	stem(path, in.bundle, sizeof(in.bundle));
	struct source src = {.path = path};
	struct zip z;
	int ret =
	        ram ? (zip_open(&z, ram->data, ram->size) ? 0 : -ENOEXEC) : source_open(&src, NULL, &z);
	if (!ret && ram) {
		z.preview = ram->preview;
		struct mallinfo mi = mallinfo();
		size_t avail = mi.fordblks;
		ret = zip_check_room(
		        &z, avail > PKG_RAM_RESERVE ? avail - PKG_RAM_RESERVE : 0, mi.mxordblk);
	}
	if (!ret && z.len > PKG_MAX) {
		ret = -ENOEXEC;
	} else if (!ret) {
		progress_start(z.len);
		step_to(ST_READ);
		ret = install_zip(&z, false, &in);
	} else if (ret == -ENOEXEC) {
		ret = -EBADMSG;
		snprintf(in.msg, sizeof(in.msg), "%s", fw89_tr("store.damaged"));
	}
	zip_close(&z);
	return package_outcome(ret, &in, upgrade, title, why, len, launcher);
}

static int package_outcome(int ret, const struct installing *in, bool upgrade, const char *title,
        char *why, size_t len, char *launcher) {
	const char *name = in->bundle;
	if (!ret && in->last[0]) {
		/* Of several modules the one the package is named after, unless the last one waits. */
		const struct appstore_module *last = appstore_find(&g_s, in->last);
		/* Use the installed module's identity, even if the user renamed the file. */
		if (launcher && last && last->kind == FW89_MODULE_UI &&
		        last->state == APPSTORE_READY && appstore_manifest(last, "launcher", 0))
			snprintf(launcher, APPSTORE_NAME_MAX + 1, "%s", last->name);
		if (!appstore_find(&g_s, name) || (last && last->state == APPSTORE_WAITING))
			name = in->last;
	}
	return outcome(ret, name, ret ? title : "", in->msg, upgrade, why, len);
}

static int install(const char *path, const struct fw89_download_buffer *ram, bool upgrade,
        const char *title, char *why, size_t len, char *launcher) {
	lock();
	int ret;
	char name[APPSTORE_NAME_MAX + 1];
	if (refuse_writes(why, len)) {
		ret = -EBUSY;
	} else if (package_path(path)) {
		ret = install_pkg(path, ram, upgrade, title, why, len, launcher);
	} else {
		size_t flen;
		int err = 0;
		uint8_t *elf = read_file(path, PKG_MAX, &flen, &err);
		char msg[160] = "";
		stem(path, name, sizeof(name));
		if (!elf) {
			ret = outcome(err ? err : -EIO, name, title, "", false, why, len);
		} else {
			ret = appstore_install(&g_s, elf, flen, NULL, msg, sizeof(msg));
			if (!ret)
				note_omitted(g_s.installed, false);
			if (!ret && g_ram && appstore_find(g_ram, g_s.installed))
				appstore_uninstall(g_ram, g_s.installed, NULL, 0);
			ret = outcome(ret, ret ? name : g_s.installed, ret ? title : "", msg, false, why, len);
			free(elf);
		}
	}
	ram_relink();
	step_to(-1);
	unlock();
	return ret;
}

int fw89_store_install(const char *path, char *why, size_t len) {
	return install(path, NULL, false, "", why, len, NULL);
}

/* ARG names a package ("NAME.pkg89", or a bare NAME that a package has) or else a module. */
static bool names_package(const char *arg, const char *name) {
	if (ends_with(arg, ".pkg89"))
		return true;
	return !is_module_file(arg) && is_package(name);
}

/* The manifest is a package's first member, stored (fw89pkg.py pkg). The package is at offset START of
 * FD, or in memory, RAM. */
/* The SIZE bytes of manifest MF, which has room for one more, become records. */
static void read_manifest_head(char *mf, uint32_t size, struct pkg_head *head);

static bool pkg_read_head(
        int fd, uint32_t start, const struct fw89_download_buffer *ram, struct pkg_head *head) {
	static char buf[1024];
	ssize_t n = sizeof(buf) - 1;
	*head = (struct pkg_head){0};
	if (ram) {
		n = ram->size < (size_t)n ? (ssize_t)ram->size : n;
		memcpy(buf, ram->data, (size_t)n);
	} else {
		n = zip_file_at(fd, start, buf, (size_t)n);
	}
	if (n < 30 || rd32((uint8_t *)buf) != 0x04034b50 || rd16((uint8_t *)buf + 8) != 0)
		return false;
	uint32_t size = rd32((uint8_t *)buf + 18), nl = rd16((uint8_t *)buf + 26),
	         xl = rd16((uint8_t *)buf + 28), at = 30 + nl + xl;
	if (nl != 8 || at > (uint32_t)n || memcmp(buf + 30, "manifest", 8))
		return false;
	/* The title comes before the lists, which may be long. */
	if (size > (uint32_t)n - at)
		size = (uint32_t)n - at;
	read_manifest_head(buf + at, size, head);
	return true;
}

static void read_manifest_head(char *mf, uint32_t size, struct pkg_head *head) {
	for (uint32_t i = 0; i < size; i++)
		if (mf[i] == '\n' || mf[i] == '\r')
			mf[i] = 0;
	mf[size] = 0;
	for (uint32_t i = 0; i < size; i += (uint32_t)strlen(mf + i) + 1) {
		const char *module = !strncmp(mf + i, "elf=", 4) || !strncmp(mf + i, "bin=", 4) ? mf + i : NULL;
		head->packages |= !strncmp(mf + i, "pkg=", 4);
		head->app |= !strncmp(mf + i, "app=", 4) || (module && ends_with(module, ".elf"));
		head->library |= module != NULL;
		if (!strncmp(mf + i, "size=", 5))
			head->size = (uint32_t)strtoul(mf + i + 5, NULL, 10);
		else if (!strncmp(mf + i, "name=", 5))
			snprintf(head->name, sizeof(head->name), "%s", mf + i + 5);
	}
	head->library &= !head->app;
	const char *t = manifest_title(mf, size + 1);
	snprintf(head->title, sizeof(head->title), "%s", t ? t : "");
}

/* A module file's .fw89.manifest section: its title records. */
static bool elf_file_title(int fd, char *out, size_t len) {
	uint8_t eh[52], sh[40];
	if (zip_file_at(fd, 0, eh, sizeof(eh)) != sizeof(eh) || memcmp(eh, "\177ELF\1\1", 6))
		return false;
	uint32_t shoff = rd32(eh + 32), shentsize = rd16(eh + 46), shnum = rd16(eh + 48),
	         shstrndx = rd16(eh + 50);
	if (shentsize != sizeof(sh) || shstrndx >= shnum ||
	        zip_file_at(fd, shoff + shstrndx * shentsize, sh, sizeof(sh)) != sizeof(sh))
		return false;
	uint32_t names = rd32(sh + 16), names_size = rd32(sh + 20);
	for (uint32_t i = 1; i < shnum; i++) {
		char name[16];
		if (zip_file_at(fd, shoff + i * shentsize, sh, sizeof(sh)) != sizeof(sh))
			return false;
		uint32_t at = rd32(sh + 0);
		if (at >= names_size || zip_file_at(fd, names + at, name, sizeof(name)) != sizeof(name) ||
		        memcmp(name, ".fw89.manifest", 15))
			continue;
		uint32_t size = rd32(sh + 20);
		char *mf = size && size <= 4096 ? malloc(size + 1) : NULL;
		bool ok = mf && zip_file_at(fd, rd32(sh + 16), mf, size) == (ssize_t)size;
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

/* About what a module's file takes in the apps area (fw89pkg.py installed_size). */
static uint32_t elf_file_size(int fd) {
	uint8_t eh[52], sh[40];
	if (zip_file_at(fd, 0, eh, sizeof(eh)) != sizeof(eh) || memcmp(eh, "\177ELF\1\1", 6))
		return 0;
	uint32_t shoff = rd32(eh + 32), shnum = rd16(eh + 48), size = 0;
	for (uint32_t i = 1; i < shnum; i++) {
		if (zip_file_at(fd, shoff + i * sizeof(sh), sh, sizeof(sh)) != sizeof(sh))
			return 0;
		if (rd32(sh + 8) & 2 /* SHF_ALLOC */ && rd32(sh + 4) != 8 /* SHT_NOBITS */)
			size += rd32(sh + 20);
	}
	return ((size + APPSTORE_PAGE - 1) & ~(APPSTORE_PAGE - 1)) + APPSTORE_PAGE;
}

uint32_t fw89_store_needs(const char *path) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	struct pkg_head head;
	uint32_t size = !package_path(path)                   ? elf_file_size(fd)
	                : pkg_read_head(fd, 0, NULL, &head) ? head.size
	                                                      : 0;
	close(fd);
	return size;
}

bool fw89_store_is_library(const char *path) {
	struct pkg_head head;
	int fd = package_path(path) ? open(path, O_RDONLY) : -1;
	if (fd < 0)
		return false;
	bool library = pkg_read_head(fd, 0, NULL, &head) && head.library;
	close(fd);
	return library;
}

int fw89_store_title(const char *what, char *out, size_t len) {
	char buf[APPSTORE_NAME_MAX + 1], bundle[APPSTORE_NAME_MAX + 1];
	const char *t = NULL;
	bool found = false;
	if (strncmp(what, "/app/", 5) && strchr(what, '/')) {
		int fd = open(what, O_RDONLY);
		if (fd < 0)
			return -ENOENT;
		struct pkg_head head;
		if (!package_path(what)) {
			found = elf_file_title(fd, out, len);
		} else if (pkg_read_head(fd, 0, NULL, &head) && head.title[0]) {
			snprintf(out, len, "%s", head.title);
			found = true;
		}
		close(fd);
		return found ? 0 : -ENOENT;
	}
	if (!enter())
		return -ENOENT;
	if (any()) {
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
			else if ((m = any_find(name)))
				t = module_title(m);
		}
		if (t)
			snprintf(out, len, "%s", t);
	}
	unlock();
	return t ? 0 : -ENOENT;
}

/* Whether module NAME (PKG: package NAME) is in memory. */
static bool names_memory(const char *name, bool pkg) {
	return g_ram && (pkg ? appstore_has_package(g_ram, name) : appstore_find(g_ram, name) != NULL);
}

/* Of the packages in memory, one that uses an installed library which goes with NAME (PKG: package
 * NAME) or with the N modules GOING, and isn't in SEEN; NULL when there is none. */
static const struct appstore_module *memory_user(const char *name, bool pkg,
        const struct appstore_module *const *going, unsigned n,
        const struct appstore_module *const *seen, unsigned nseen) {
	for (unsigned i = 0; g_ram && i < g_ram->n; i++) {
		const struct appstore_module *m = &g_ram->rec[i];
		bool known = !g_ram->live[i] || m->kind == FW89_STORE_FILES;
		for (unsigned k = 0; k < nseen && !known; k++)
			known = !strcmp(seen[k]->bundle, m->bundle) && store_of(seen[k]) == g_ram;
		for (unsigned pass = 0; pass < 2 && !known; pass++) {
			const char *req;
			for (unsigned k = 0; (req = appstore_manifest(m, pass ? "uses" : "requires", k)); k++) {
				char lib[APPSTORE_NAME_MAX + 1];
				snprintf(lib, sizeof(lib), "%.*s", (int)strcspn(req, ">"), req);
				const struct appstore_module *l = appstore_find(g_ram, lib) ? NULL
				                                                            : appstore_find(&g_s, lib);
				if (!l)
					continue;
				if (!strcmp(pkg ? l->bundle : l->name, name))
					return m;
				for (unsigned g = 0; g < n; g++)
					if (going[g] == l)
						return m;
			}
		}
	}
	return NULL;
}

/* Adds the users in memory to the N of MAX in OUT, their packages whole: how many it is then. */
static unsigned memory_users(const char *name, bool pkg, const struct appstore_module **out,
        unsigned n, unsigned max) {
	const struct appstore_module *m;
	unsigned flash = n;
	while (n < max && (m = memory_user(name, pkg, out, flash, out + flash, n - flash))) {
		const char *bundle = m->bundle;
		for (unsigned i = 0; i < g_ram->n && n < max; i++)
			if (g_ram->live[i] && g_ram->rec[i].kind != FW89_STORE_FILES &&
			        !strcmp(g_ram->rec[i].bundle, bundle))
				out[n++] = &g_ram->rec[i];
		unsigned more = appstore_users(g_ram, bundle, true, out + n, max - n);
		n += more < max - n ? more : max - n;
	}
	return n;
}

static unsigned users_of(const char *arg, const struct appstore_module **out, unsigned max);

/* Before installed ARG goes with its users: those in memory. */
static int drop_memory_users(const char *arg, char *msg, size_t len) {
	const struct appstore_module *u[CLOSE_MAX];
	for (unsigned left = g_ram ? g_ram->n : 0; left; left--) {
		unsigned n = users_of(arg, u, CLOSE_MAX), i = 0;
		char bundle[APPSTORE_NAME_MAX + 1];
		while (i < n && store_of(u[i]) != g_ram)
			i++;
		if (i == n)
			break;
		snprintf(bundle, sizeof(bundle), "%s", u[i]->bundle);
		int ret = appstore_uninstall_users(g_ram, bundle, true, msg, len);
		if (ret)
			return ret;
	}
	return 0;
}

static int uninstall(const char *arg, bool users, char *why, size_t len) {
	char buf[APPSTORE_NAME_MAX + 1], title[64];
	const char *name = bare_name(arg, buf, sizeof(buf));
	lock();
	if (fw89_store_title(arg, title, sizeof(title)))
		snprintf(title, sizeof(title), "%s", name);
	progress_start(0);
	step_to(ST_REMOVE);
	int ret = -EBUSY;
	bool pkg = names_package(arg, name), memory = names_memory(name, pkg);
	if (memory)
		pins_close();
	if (memory || !refuse_writes(why, len)) {
		struct appstore *s = memory ? g_ram : &g_s;
		char msg[160] = "";
		char omitted[APPSTORE_NAME_MAX + 1] = "";
		const struct appstore_module *one = pkg ? NULL : appstore_find(s, name);
		if (!memory)
			snprintf(omitted, sizeof(omitted), "%s", pkg ? name : one ? one->bundle : "");
		char(*gone)[APPSTORE_NAME_MAX + 1] = memory ? NULL : calloc(APPSTORE_MAX, sizeof(*gone));
		unsigned ngone = gone ? release_bundles(s, gone) : 0;
		ret = memory || gone ? 0 : -ENOMEM;
		if (!ret && users && !memory)
			ret = drop_memory_users(arg, msg, sizeof(msg));
		ret = ret     ? ret
		      : users ? appstore_uninstall_users(s, name, pkg, msg, sizeof(msg))
		      : pkg ? appstore_uninstall_package(s, name, msg, sizeof(msg))
		            : appstore_uninstall(s, name, msg, sizeof(msg));
		/* Its users' packages too, and what went before the job stopped. */
		ngone = ngone ? release_gone(s, gone, ngone) : 0;
		for (unsigned i = 0; i < ngone; i++)
			note_omitted(gone[i], true);
		if (!ret && *omitted)
			note_omitted(omitted, true);
		free(gone);
		if (!memory)
			ram_relink();
		const char *kept = pkg && !ret ? strstr(msg, ", but ") : NULL;
		char lib[APPSTORE_NAME_MAX + 1] = "";
		if (kept)
			sscanf(kept + 6, "%31s", lib);
		const char *key = kept && *lib     ? "store.uninstalled_kept"
		                  : !ret           ? memory ? "store.removed" : "store.uninstalled"
		                  : ret == -ENOENT ? "store.not_installed"
		                  : ret == -EBUSY  ? "store.lib_in_use"
		                                   : "store.failed";
		const char *detail = kept && *lib ? lib : ret && !*msg ? reason(ret) : msg;
		module_say(why, len, key, name, 0, detail);
		syslog(ret ? LOG_WARNING : LOG_INFO, "store: %s (%d)\n", why, ret);
		module_say(why, len, key, title, 0, detail);
	}
	step_to(-1);
	unlock();
	return ret;
}

int fw89_store_uninstall(const char *arg, char *why, size_t len) {
	return uninstall(arg, false, why, len);
}

/* The modules an uninstall of ARG takes along (appstore_users): how many of MAX in OUT. */
static unsigned users_of(const char *arg, const struct appstore_module **out, unsigned max) {
	char buf[APPSTORE_NAME_MAX + 1];
	const char *name = bare_name(arg, buf, sizeof(buf));
	bool pkg = names_package(arg, name), memory = names_memory(name, pkg);
	if (!memory && !mounted())
		return 0;
	unsigned n = appstore_users(memory ? g_ram : &g_s, name, pkg, out, max);
	n = n < max ? n : max;
	return memory ? n : memory_users(name, pkg, out, n, max);
}

unsigned fw89_store_users(const char *arg, char *list, size_t len) {
	const struct appstore_module *m[CLOSE_MAX];
	static char names[CLOSE_MAX][48]; /* not on the UI's stack */
	unsigned n = 0, k = 0;
	if (len)
		list[0] = 0;
	if (!enter())
		return 0;
	n = users_of(arg, m, CLOSE_MAX);
	/* The apps, by the name the user knows, then the packages without one. */
	for (unsigned i = 0; i < n; i++) {
		if (m[i]->kind == FW89_MODULE_LIBRARY)
			continue;
		const char *shown = shown_name(m[i]->name), *title = module_title(m[i]);
		snprintf(names[k++], sizeof(names[0]), "%s",
		        shown == m[i]->name && title ? title : shown);
	}
	for (unsigned i = 0; i < n; i++) {
		bool named = false;
		for (unsigned j = 0; j < n && !named; j++)
			named = (j < i || m[j]->kind != FW89_MODULE_LIBRARY) &&
			        !strcmp(m[j]->bundle, m[i]->bundle);
		if (named)
			continue;
		const char *title = package_title(m[i]->bundle);
		snprintf(names[k++], sizeof(names[0]), "%s", title ? title : m[i]->bundle);
	}
	unlock();
	name_list(names[0], k, sizeof(names[0]), false, list, len);
	return n;
}

/* --- Running a package without installing it --------------------------------------------------- */

static bool zip_has(const struct zip *z, const char *want, bool inner);

static int load_package(struct source *src, const struct zip *z, struct installing *in);

/* Before module ELF of the package Z goes into memory: the libraries it links to or uses that are
 * neither in Z nor there yet, from beside the package. */
static int bring_libraries(const uint8_t *elf, size_t len, const struct zip *z,
        struct installing *in) {
	struct source *src = (struct source *)in->from;
	struct elfload *m = malloc(sizeof(*m));
	int ret = m ? 0 : -ENOMEM;
	if (m && len >= 12 && !memcmp(elf + 4, "FW89APP3", 8)) {
		struct appstore_part part;
		uint32_t n = 0;
		memset(m, 0, sizeof(*m));
		ret = appstore_bin_info(elf, len, &part, &m->manifest, &n);
		m->manifest_len = n;
	} else if (m && elfload_parse(m, elf, len))
		ret = -ENOEXEC;
	const char *kind;
	for (unsigned i = 0, pass = 0; !ret && pass < 2; i++) {
		const char *r = elfload_manifest(m, pass ? "uses" : "requires", i);
		if (!r) {
			i = (unsigned)-1;
			pass++;
			continue;
		}
		char name[APPSTORE_NAME_MAX + 1];
		const char *ge = strstr(r, ">=");
		snprintf(name, sizeof(name), "%.*s", (int)(ge ? (size_t)(ge - r) : strlen(r)), r);
		if (!strcmp(name, "core") || (z && zip_has(z, name, false)))
			continue;
		const struct appstore_module *have = any_find(name);
		if (have && have->kind == FW89_MODULE_LIBRARY && have->state != APPSTORE_WAITING &&
		        have->state != APPSTORE_REBUILD &&
		        (!ge || elfload_version_cmp(have->version, ge + 2) >= 0))
			continue;
		struct zip lib = {.fd = -1};
		int err = src->depth < 4 ? source_open(src, name, &lib) : -ELOOP;
		if (!err) {
			struct installing *sub = calloc(1, sizeof(*sub));
			err = sub ? 0 : -ENOMEM;
			if (sub) {
				sub->to = in->to;
				sub->from = src;
				snprintf(sub->bundle, sizeof(sub->bundle), "%s", name);
				src->depth++;
				err = load_package(src, &lib, sub);
				src->depth--;
			}
			if (err == -EBADMSG && !pass)
				snprintf(in->msg, sizeof(in->msg), "%s: %.100s", name, sub->msg);
			free(sub);
		}
		zip_close(&lib);
		if (err == -ENOMEM || (err == -EBADMSG && !pass)) {
			ret = err;
		} else if (err) {
			/* One it only uses may be missing: the app says so when it wants it. */
			syslog(LOG_WARNING, "store: %s: no %s beside it (%d)\n", in->bundle, name, err);
			snprintf(src->missing, sizeof(src->missing), "%s", name);
			ret = pass ? 0 : -ENOLINK;
		}
	}
	kind = ret ? NULL : elfload_manifest(m, "kind", 0);
	if (kind && strcmp(kind, "library") && !g_ran[0] && !src->depth) {
		const char *name = elfload_manifest(m, "name", 0);
		snprintf(g_ran, sizeof(g_ran), "%s", name ? name : "");
		g_ran_kind = strcmp(kind, "ui") ? FW89_MODULE_CONSOLE : FW89_MODULE_UI;
	}
	free(m);
	return ret;
}

/* Whether the package IN is linked, after RET of its installation: if not, nothing of it stays. */
static int loaded(struct source *src, struct installing *in, int ret) {
	for (unsigned i = 0; !ret && i < g_ram->n; i++) {
		const struct appstore_module *m = &g_ram->rec[i];
		if (!g_ram->live[i] || strcmp(m->bundle, in->bundle) || m->kind == APPSTORE_RESOURCES ||
		        m->state == APPSTORE_READY)
			continue;
		snprintf(src->missing, sizeof(src->missing), "%s", m->missing);
		ret = -ENOLINK;
	}
	if (ret) {
		appstore_uninstall_package(g_ram, in->bundle, NULL, 0);
		return ret;
	}
	if (src->depth && src->nloaded < sizeof(src->loaded) / sizeof(src->loaded[0]))
		snprintf(src->loaded[src->nloaded++], sizeof(src->loaded[0]), "%s", in->bundle);
	return 0;
}

/* Puts package Z into memory in place of one of its name. Store held. */
static int load_package(struct source *src, const struct zip *z, struct installing *in) {
	uint32_t packed;
	unsigned nfiles;
	int ret = zip_look(z, in, &nfiles, &packed);
	if (ret || packed)
		return ret ? ret : -ENOEXEC;
	/* The old copy's memory first, unless others use its libraries: those follow the new ones. */
	if (appstore_has_package(g_ram, in->bundle) && !appstore_users(g_ram, in->bundle, true, NULL, 0)) {
		ret = appstore_uninstall_package(g_ram, in->bundle, in->msg, sizeof(in->msg));
		if (ret)
			return ret;
	}
	return loaded(src, in, install_zip(z, true, in));
}

static int load_module(struct source *src, const uint8_t *elf, size_t len, struct installing *in) {
	int ret = bring_libraries(elf, len, NULL, in);
	if (!ret)
		ret = appstore_install(g_ram, elf, len, NULL, in->msg, sizeof(in->msg));
	return loaded(src, in, ret);
}

static int close_package(const struct zip *z, const char *single, char *why, size_t len);

/* The name in the manifest of module file ELF, "" when it isn't one. */
static void module_file_name(const uint8_t *elf, size_t len, char out[APPSTORE_NAME_MAX + 1]) {
	struct elfload *m = malloc(sizeof(*m));
	const char *name = m && !elfload_parse(m, elf, len) ? elfload_manifest(m, "name", 0) : NULL;
	snprintf(out, APPSTORE_NAME_MAX + 1, "%s", name ? name : "");
	free(m);
}

static int load(struct source *src, const struct zip *z, const uint8_t *elf, size_t elen,
        struct installing *in) {
	return !in->to ? -ENOMEM : z ? load_package(src, z, in) : load_module(src, elf, elen, in);
}

/* Whether a module of package BUNDLE in memory links to a library of package OTHER there. */
static bool links_to(const char *bundle, const char *other) {
	const struct appstore_module *users[8];
	unsigned n = other ? appstore_users(g_ram, other, true, users, 8) : 0;
	for (unsigned i = 0; i < n && i < 8; i++)
		if (!strcmp(users[i]->bundle, bundle))
			return true;
	return false;
}

/* Drops up to MAX packages in memory that nothing runs of, but not KEEP and what adds to its
 * libraries: how many. NAME, if any, gets one's title. */
static unsigned drop_idle(const char *keep, unsigned max, char *name, size_t len) {
	unsigned dropped = 0;
	for (unsigned i = 0; i < APPSTORE_MAX && dropped < max; i++) {
		char bundle[APPSTORE_NAME_MAX + 1];
		if (i >= g_ram->n || !g_ram->live[i])
			continue;
		snprintf(bundle, sizeof(bundle), "%s", g_ram->rec[i].bundle);
		if (keep && (!strcmp(bundle, keep) || links_to(bundle, keep)))
			continue;
		const char *title = package_title(bundle);
		char shown[96];
		snprintf(shown, sizeof(shown), "%s", title ? title : bundle);
		if (appstore_uninstall_users(g_ram, bundle, true, NULL, 0))
			continue;
		if (name)
			snprintf(name, len, "%s", shown);
		syslog(LOG_INFO, "store: %s left memory to make room\n", bundle);
		dropped++;
	}
	return dropped;
}

void sdk_store_make_room(const char *keep, bool (*enough)(void *ctx), void *ctx) {
	char name[96] = "", text[160];
	unsigned dropped = 0;
	/* One by one, unlocked between them: ENOUGH may open a package's library. */
	do {
		if (!g_ram || !enter())
			break;
		unsigned one = drop_idle(keep, 1, name, sizeof(name));
		unlock();
		if (!one)
			break;
		dropped++;
	} while (!enough(ctx));
	if (!dropped)
		return;
	module_say(text, sizeof(text), dropped > 1 ? "store.made_room_many" : "store.made_room", name, 0,
	        NULL);
	fw89_toast_show(text, FW89_ICON_INFO | FW89_ICON_FILL);
}

/* The job of FW89_STORE_JOB_RUN: ARG is "PATH" or "PATH\nPACKAGE". */
static int run_from_file(char *arg, char *why, size_t len) {
	struct source src = {.path = arg};
	struct installing *in = calloc(1, sizeof(*in));
	char *member = strchr(arg, '\n'), title[64] = "";
	if (member)
		*member++ = 0;
	src.collection = member != NULL;
	bool module = is_module_file(arg);
	g_ran[0] = 0;
	struct zip z = {.fd = -1};
	uint8_t *elf = NULL;
	size_t elen = 0;
	int ret = in ? 0 : -ENOMEM;
	if (in && module) {
		elf = read_file(arg, PKG_MAX, &elen, &ret);
	} else if (in) {
		ret = source_open(&src, member, &z);
		progress_start(z.len);
		step_to(ST_READ);
	}
	if (!ret) {
		stem(member ? member : arg, in->bundle, sizeof(in->bundle));
		if (member)
			snprintf(in->bundle, sizeof(in->bundle), "%s", member);
		if (module)
			module_file_name(elf, elen, in->bundle);
		ret = close_package(module ? NULL : &z, in->bundle, why, len);
		if (ret) {
			zip_close(&z);
			free(elf);
			free(in);
			step_to(-1);
			return ret;
		}
		lock();
		pins_close();
		in->to = ram_store();
		in->from = &src;
		ret = load(&src, module ? NULL : &z, elf, elen, in);
		/* Once more without the packages nothing runs of: they can be opened again. */
		if (ret == -ENOMEM && in->to) {
			unsigned dropped = src.nloaded;
			while (src.nloaded)
				appstore_uninstall_package(g_ram, src.loaded[--src.nloaded], NULL, 0);
			dropped += drop_idle(NULL, APPSTORE_MAX, NULL, 0);
			if (dropped) {
				g_ran[0] = 0;
				ret = load(&src, module ? NULL : &z, elf, elen, in);
			}
		}
		const char *shown = ret ? NULL : package_title(in->bundle);
		snprintf(title, sizeof(title), "%s", shown ? shown : g_job.head.title);
		while (ret && src.nloaded)
			appstore_uninstall_package(g_ram, src.loaded[--src.nloaded], NULL, 0);
		unlock();
	}
	zip_close(&z);
	free(elf);
	step_to(-1);
	const char *name = title[0] ? title : in && in->bundle[0] ? in->bundle : g_job.name;
	module_say(why, len,
	        !ret              ? "store.in_memory"
	        : ret == -ENOMEM  ? "store.no_memory"
	        : ret == -ENOLINK ? "store.needs"
	        : ret == -ENOEXEC ? "program.not_module"
	        : ret == -ENOSYS  ? "program.needs_newer"
	        : ret == -EBUSY   ? "store.close_first"
	        : ret == -ENOENT && in && in->msg[0] ? "store.other_version"
	                          : "store.failed",
	        name, 0, ret == -ENOLINK ? src.missing : in && in->msg[0] ? in->msg : reason(ret));
	syslog(ret ? LOG_WARNING : LOG_INFO, "store: run %s: %s (%d)\n", name, why, ret);
	if (ret == -ENOMEM && in && in->msg[0])
		syslog(LOG_WARNING, "store: %s\n", in->msg);
	struct mallinfo mi = mallinfo();
	syslog(LOG_INFO, "store: %u modules in memory, %lu KiB of memory free, %lu in one piece\n",
	        g_ram ? appstore_count(g_ram) : 0, (unsigned long)mi.fordblks / 1024,
	        (unsigned long)mi.mxordblk / 1024);
	free(in);
	return ret;
}

const char *fw89_store_ran(int *kind) {
	*kind = g_ran_kind;
	return g_ran;
}

int fw89_store_members(const char *path, struct fw89_store_member **out) {
	struct source src = {.path = path};
	struct fw89_store_member *list = NULL;
	struct zip z;
	*out = NULL;
	int ret = source_open(&src, NULL, &z), n = 0;
	for (uint32_t i = 0, at = 0; !ret && i < z.count; i++) {
		struct zip_member e;
		struct fw89_store_member m = {0};
		struct pkg_head head;
		ret = zip_next(&z, &at, &e);
		if (ret || e.method || !zip_is_package(e.name) || !pkg_read_head(z.fd, e.at, NULL, &head) ||
		        !head.app)
			continue;
		stem(e.name, m.name, sizeof(m.name));
		snprintf(m.title, sizeof(m.title), "%.47s", head.title[0] ? head.title : m.name);
		struct fw89_store_member *more = realloc(list, (size_t)(n + 1) * sizeof(*list));
		if (!more)
			break;
		list = more;
		list[n++] = m;
	}
	zip_close(&z);
	*out = list;
	return n ? n : ret;
}

/* --- Jobs ------------------------------------------------------------------------------------- */
static int relink_job(char *why, size_t len) {
	lock();
	bool skip[APPSTORE_MAX] = {0};
	bool deferred = sdk_deferred(&g_s, skip);
	relink_now(skip);
	unsigned waiting = 0;
	for (unsigned i = 0; i < appstore_count(&g_s); i++)
		waiting += !(deferred && appstore_at(&g_s, i)->state == APPSTORE_STALE) &&
		           appstore_at(&g_s, i)->state != APPSTORE_READY &&
		           appstore_at(&g_s, i)->kind != FW89_STORE_FILES;
	unlock();
	snprintf(why, len, "%s", fw89_tr(waiting ? "store.relink_partly" : "store.relinked"));
	return waiting ? -ENOEXEC : 0;
}

/* --- Closing running apps before a store job writes (D111) ----------------------------------- */

/* The app that started the store job (fw89_store_run): refused, not closed, when the job removes
 * or replaces it. */
static char g_keep[32];

#define CLOSE_WAIT_MS  10000
#define THREAD_WAIT_MS 30000 /* a name lookup without an answer takes longer than an app's close \
	                          */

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
static bool zip_has(const struct zip *z, const char *want, bool inner) {
	bool found = false;
	for (uint32_t i = 0, at = 0; !found && i < z->count; i++) {
		char buf[APPSTORE_NAME_MAX + 1];
		struct zip_member m;
		struct zip_data d;
		struct zip one;
		if (zip_next(z, &at, &m))
			break;
		if (is_module(m.name)) {
			stem(m.name, buf, sizeof(buf));
			found = !strcmp(buf, want);
		} else if (!inner && zip_is_package(m.name) && !zip_read(z, &m, &d)) {
			found = zip_open(&one, d.data, m.usize) && zip_has(&one, want, true);
			free(d.mem);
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
	if (package_path(path)) {
		struct zip z;
		found = zip_open(&z, f, len) && zip_has(&z, want, false);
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

/* A package that is installed while it is received. */
static struct stream {
	struct sdk_package_stream p;
	struct installing in;
	char replaced[1][APPSTORE_NAME_MAX + 1], title[64];
	bool locked, has_caller;
	unsigned parts; /* of its old version */
} *g_stream;

static bool receives(void) {
	return g_job.kind == FW89_STORE_JOB_UPDATE || g_job.streamed;
}

/* Whether the job removes or replaces module NAME. */
static bool job_targets(const char *name) {
	g_close.n = 0;
	if (g_job.kind == FW89_STORE_JOB_UNINSTALL || g_job.kind == FW89_STORE_JOB_UNINSTALL_USERS) {
		const struct appstore_module *u[CLOSE_MAX];
		char buf[APPSTORE_NAME_MAX + 1];
		const char *arg = bare_name(g_job.arg, buf, sizeof(buf));
		lock();
		if (names_package(g_job.arg, arg)) {
			const struct appstore *s = store_with(arg);
			for (unsigned i = 0; i < s->n; i++)
				if (s->live[i] && s->rec[i].kind != FW89_STORE_FILES &&
				        !strcmp(s->rec[i].bundle, arg))
					close_add(s->rec[i].name, strlen(s->rec[i].name));
		} else {
			close_add(arg, strlen(arg));
		}
		unsigned n = g_job.kind == FW89_STORE_JOB_UNINSTALL ? 0 : users_of(g_job.arg, u, CLOSE_MAX);
		for (unsigned i = 0; i < n; i++)
			close_add(u[i]->name, strlen(u[i]->name));
		unlock();
	} else if (g_job.kind == FW89_STORE_JOB_INSTALL) {
		if (g_job.streamed)
			return g_stream->has_caller;
		if (g_job.ram.data) {
			struct zip z;
			return zip_open(&z, g_job.ram.data, g_job.ram.size) && zip_has(&z, name, false);
		}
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
	unsigned n = any_running(r, CLOSE_MAX);
	for (unsigned i = 0; i < n; i++)
		close_add(r[i]->name, strlen(r[i]->name));
	unlock();
	return g_close.n;
}

/* The open ones among them: the name of one, or NULL. */
static const char *close_open(void) {
	const char *open = NULL;
	lock();
	for (unsigned i = 0; i < g_close.n && !open; i++) {
		if (any_open(g_close.name[i]))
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

/* Has the UI thread stop what in the image still holds a library, of WHICH (1 << HOLD_*), and
 * waits for it to let go: 0, or -EBUSY with why. */
static int stop_holders(unsigned which, char *why, size_t len) {
	unsigned mask = holders() & which;
	if (!mask)
		return 0;
	g_close.stop = mask;
	syslog(LOG_INFO, "store: stopping %x for the job\n", mask);
	atomic_store(&g_close.phase, 3);
	uint32_t t0 = now_ms();
	while ((mask = holders() & which) != 0 && now_ms() - t0 < CLOSE_WAIT_MS)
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

/* Has the UI thread close the apps and programs in g_close and waits until they are unloaded: 0, or
 * -EBUSY with why. */
static int close_listed(char *why, size_t len) {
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
			if (!any_open(g_close.name[i]))
				memmove(g_close.closed[k++], g_close.closed[i], sizeof(g_close.closed[0]));
		}
		unlock();
		g_close.nclosed = k;
		say_title(why, len, "store.cant_close", open, NULL);
		syslog(LOG_WARNING, "store: %s\n", why);
		return -EBUSY;
	}
	return 0;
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
		keep_runs = any_open(g_keep);
		unlock();
	}
	if (keep_runs && job_targets(g_keep)) {
		say_title(why, len, "store.close_first", g_keep, NULL);
		return -EBUSY;
	}
	int ret = close_collect() ? close_listed(why, len) : 0;
	return ret ? ret : stop_holders(~0u, why, len);
}

/* The installed module whose code a thread that a closed app left behind (threads.c) still runs. */
static const char *thread_holder(bool memory) {
	const char *name = NULL;
	lock();
	for (unsigned i = 0; i < LATE_MAX && !name; i++) {
		const struct appstore_module *m = atomic_load(&g_late[i]);
		if (m && left_running(m))
			name = m->name;
	}
	for (unsigned k = 0; k < 2; k++) {
		const struct appstore *s = k ? g_ram : &g_s;
		for (unsigned i = 0; s && i < s->n && !name; i++) {
			const struct appstore_module *m = &s->rec[i];
			if (m->code_size && !(memory && m->opened && !late(m)) &&
			        module_thread_in(m->code, m->code + m->code_size))
				name = m->name;
		}
	}
	unlock();
	return name;
}

/* Waits for those threads, as the job erases and moves code: 0, or -EBUSY with why. MEMORY: a job
 * that only changes what is in memory leaves open apps alone. */
static int wait_threads(bool memory, char *why, size_t len) {
	const char *name;
	uint32_t t0 = now_ms();
	while ((name = thread_holder(memory)) != NULL && now_ms() - t0 < THREAD_WAIT_MS)
		usleep(50 * 1000);
	if (!name)
		return 0;
	say_title(why, len, "store.cant_close", name, NULL);
	syslog(LOG_WARNING, "store: %s\n", why);
	return -EBUSY;
}

/* Whether module NAME comes with the package Z, or is the lone module SINGLE without one. */
static bool package_has(const struct zip *z, const char *single, const char *name) {
	return z ? zip_has(z, name, false) : !strcmp(single, name);
}

/* Whether M, or a library in memory that it needs, needs a module of the package (package_has). */
static bool needs_package(const struct appstore_module *m, const struct zip *z, const char *single,
        unsigned depth) {
	char provider[APPSTORE_NAME_MAX + 1];
	const char *req;
	for (unsigned pass = 0; pass < 2; pass++)
		for (unsigned k = 0; (req = appstore_manifest(m, pass ? "uses" : "requires", k)); k++) {
			snprintf(provider, sizeof(provider), "%.*s", (int)strcspn(req, ">"), req);
			if (package_has(z, single, provider))
				return true;
			const struct appstore_module *l = appstore_find(g_ram, provider);
			if (l && depth < 8 && needs_package(l, z, single, depth + 1))
				return true;
		}
	return false;
}

/* Before package Z goes into memory: what runs of the package it stands in for, and of the one
 * in memory that it replaces with its users. A library the image holds from there is let go too. */
static int close_package(const struct zip *z, const char *single, char *why, size_t len) {
	const struct appstore_module *r[CLOSE_MAX];
	g_close.nclosed = 0;
	g_close.stopped = 0;
	g_close.n = 0;
	unsigned held = 0;
	lock();
	unsigned n = any_running(r, CLOSE_MAX);
	for (unsigned i = 0; i < n; i++)
		if (package_has(z, single, r[i]->name) ||
		        (store_of(r[i]) == g_ram && needs_package(r[i], z, single, 0)))
			close_add(r[i]->name, strlen(r[i]->name));
	for (unsigned i = 0; i < HELD_MAX; i++) {
		const struct appstore_module *m = g_held[i].m;
		if (m && store_of(m) == g_ram &&
		        (package_has(z, single, m->name) || needs_package(m, z, single, 0)))
			held |= 1u << g_held[i].by;
	}
	unlock();
	int ret = g_close.n ? close_listed(why, len) : 0;
	if (!ret && held)
		ret = stop_holders(held, why, len);
	return ret ? ret : wait_threads(true, why, len);
}

/* Before an uninstall of what is in memory: only that and what uses it is closed. */
static int close_memory(char *why, size_t len) {
	const struct appstore_module *r[CLOSE_MAX];
	char hit[CLOSE_MAX][APPSTORE_NAME_MAX + 1];
	unsigned k = 0;
	g_close.nclosed = 0;
	g_close.stopped = 0;
	if (g_keep[0] && any_open(g_keep) && job_targets(g_keep)) {
		say_title(why, len, "store.close_first", g_keep, NULL);
		return -EBUSY;
	}
	lock();
	unsigned n = any_running(r, CLOSE_MAX);
	for (unsigned i = 0; i < n; i++)
		if (job_targets(r[i]->name))
			snprintf(hit[k++], sizeof(hit[0]), "%s", r[i]->name);
	unsigned held = 0;
	for (unsigned i = 0; i < HELD_MAX; i++) {
		const struct appstore_module *m = g_held[i].m;
		if (m && store_of(m) == g_ram && job_targets(m->name))
			held |= 1u << g_held[i].by;
	}
	unlock();
	g_close.n = 0;
	for (unsigned i = 0; i < k; i++)
		close_add(hit[i], strlen(hit[i]));
	int ret = g_close.n ? close_listed(why, len) : 0;
	return !ret && held ? stop_holders(held, why, len) : ret;
}

static bool job_in_memory(void) {
	char buf[APPSTORE_NAME_MAX + 1];
	const char *name = bare_name(g_job.arg, buf, sizeof(buf));
	lock();
	bool ret = names_memory(name, names_package(g_job.arg, name));
	unlock();
	return ret;
}

/* On the UI thread, from fw89_store_job_get: the closes close_targets asked for. The dialog of
 * an app closed here goes with it: its job's result is then a toast. */
static void close_now(void) {
	if (atomic_load(&g_close.phase) == 3) {
		if (g_close.stop & 1u << HOLD_AUDIO) {
			struct fw89_playback p;
			sdk_media_call(MEDIAD_REQ_STOP, NULL, NULL);
			if (!fw89_audio_query_playback(&p) && p.state != FW89_PLAYBACK_STOPPED)
				fw89_audio_stop();
		}
		if (g_close.stop & 1u << HOLD_JAVA)
			fw89_java_stop();
		if (g_close.stop & 1u << HOLD_SSH)
			fw89_bluetooth_ssh_control(FW89_SSH_STOP, NULL);
		g_close.stopped = g_close.stop;
		atomic_store(&g_close.phase, 4);
		return;
	}
	if (atomic_load(&g_close.phase) != 1)
		return;
	for (unsigned i = 0; i < g_close.n; i++) {
		snprintf(g_close.closed[i], sizeof(g_close.closed[i]), "%s", shown_name(g_close.name[i]));
		fw89_app *app = g_run.s ? fw89_screen_app(g_run.s) : NULL;
		const struct fw89_app_definition *def = app ? fw89_app_get_definition(app) : NULL;
		if (def && def->id && !strcmp(def->id, g_close.name[i]))
			g_run.s = NULL;
		sdk_ui_close_module(g_close.name[i]);
		module_stop_named(g_close.name[i]);
	}
	g_close.nclosed = g_close.n;
	atomic_store(&g_close.phase, 2);
}

static int job_start(
        int kind, const char *arg, const char *caller, const struct fw89_download_buffer *ram);

/* Beside the SDK's FW89_STORE_JOB_*: sdk_store_evacuate(). */
#define JOB_EVACUATE (-1)
static struct fw89_release *g_release;

static int check_room(char *why, size_t len);

int sdk_release_check(struct fw89_release *update, unsigned mode) {
	if (atomic_load(&g_job_running))
		return -EBUSY;
	lock();
	int ret = mounted() ? 0 : -ENODEV;
	if (!ret && mode != RELEASE_CORE)
		ret = sdk_state_load(&update->r.state);
	if (!ret)
		ret = release_plan(&update->r, &g_s, update->commit, mode);
	if (!ret && !update->r.resume && update->r.firmware &&
	        (update->r.changes || update->r.removals))
		ret = sdk_pending(&update->r, true);
	if (!ret && update->r.changes) {
		struct mallinfo mi = mallinfo();
		unsigned meta = update->r.workspace, block = update->r.block_workspace;
		unsigned largest = meta > block ? meta : block;
		if ((unsigned)mi.mxordblk <
		                (largest > sdk_release_workspace() ? largest : sdk_release_workspace()) ||
		        (unsigned)mi.fordblks < meta + block + 512 * 1024)
			ret = -ENOMEM;
	}
	unlock();
	return ret;
}

int sdk_release_approved(void) {
	char digest[65], channel[8];
	unsigned mode;
	if (atomic_load(&g_job_running))
		return -EBUSY;
	lock();
	int ret = sdk_state_approval(digest, channel, &mode);
	unlock();
	return ret;
}

bool fw89_release_pending(char digest[65], char channel[8], unsigned *mode) {
	if (atomic_load(&g_job_running))
		return false;
	lock();
	bool pending = sdk_state_approval(digest, channel, mode) > 0;
	unlock();
	return pending;
}

int fw89_release_cancel(void) {
	if (atomic_load(&g_job_running))
		return -EBUSY;
	lock();
	int ret = sdk_pending(NULL, false);
	if (!ret) {
		sdk_clear_packages(PHONE_DISK);
		sdk_clear_packages(CARD_DISK);
	}
	unlock();
	return ret;
}

static void received_block(unsigned bytes) {
	atomic_fetch_add(&g_pr.read, bytes);
}

static atomic_uint g_cached;

static void cached_block(unsigned bytes) {
	atomic_fetch_add(&g_cached, bytes);
	atomic_fetch_add(&g_pr.read, bytes);
}

static struct fetch_result g_fault; /* of the last update */

const struct fetch_result *fw89_release_fault(void) {
	return g_fault.err || g_fault.status ? &g_fault : NULL;
}

/* An update needs the store to itself only from its first write on: what fails before that closes
 * no app. */
static int update_writes(void) {
	int ret = close_targets(g_job.why, sizeof(g_job.why));
	if (!ret)
		ret = wait_threads(false, g_job.why, sizeof(g_job.why));
	if (ret)
		return ret;
	lock();
	if (!refuse_writes(g_job.why, sizeof(g_job.why)))
		return 0;
	unlock();
	return -EBUSY;
}

static int update_job(char *why, size_t len) {
	progress_start(g_release->r.bytes - (g_release->r.firmware ? g_release->r.core_bytes : 0));
	g_release->received = received_block;
	g_release->cached = cached_block;
	g_release->writing = update_writes;
	step_to(ST_CHECK);
	int ret = sdk_release_apply(&g_s, g_release);
	step_to(-1);
	if (g_depth && pthread_equal(g_owner, pthread_self())) {
		ram_relink();
		unlock();
	}
	g_fault = g_release->fault;
	if (!*why)
		snprintf(why, len, "%s",
		        fw89_tr(!ret                    ? "market.complete"
		                : g_release->r.firmware ? "market.not_installed"
		                                        : "market.interrupted"));
	return ret;
}

static unsigned parts_of(const char *bundle) {
	unsigned n = 0;
	for (unsigned i = 0; i < g_s.n; i++)
		n += g_s.live[i] && !strcmp(g_s.rec[i].bundle, bundle);
	return n;
}

static int stream_accept(const char *manifest, uint32_t len) {
	int ret = package_limits((const uint8_t *)manifest, len, &g_stream->in);
	if (ret)
		return ret;
	char *copy = malloc(len + 1), own[sizeof(g_keep) + 20];
	if (!copy)
		return -ENOMEM;
	memcpy(copy, manifest, len + 1);
	read_manifest_head(copy, len, &g_job.head);
	free(copy);
	snprintf(own, sizeof(own), "\nbin=modules/%s.bin\n", g_keep);
	g_stream->has_caller = g_keep[0] && strstr(manifest, own);
	return check_room(g_job.why, sizeof(g_job.why));
}

static int stream_writes(void) {
	int ret = update_writes();
	if (ret)
		return ret;
	g_stream->locked = true;
	g_stream->parts = parts_of(g_stream->in.bundle);
	if (g_stream->p.parts > 1)
		partial_begin(g_stream->in.bundle);
	strcpy(g_stream->replaced[0], g_stream->in.bundle);
	appstore_replacing(&g_s, g_stream->replaced, 1);
	return 0;
}

static int stream_job(char *why, size_t len) {
	struct stream *st = g_stream;
	progress_start(st->p.bytes);
	step_to(ST_CHECK);
	int ret = sdk_package_stream(&g_s, &st->p);
	step_to(-1);
	g_fault = st->p.fault;
	if (st->locked)
		appstore_replacing(&g_s, NULL, 0);
	else
		lock();
	const bool changed = ret && (st->p.last[0] || parts_of(st->in.bundle) < st->parts);
	g_broke = changed && st->parts;
	if (changed)
		partial_remove(st->in.bundle);
	else if (st->locked && st->p.parts > 1)
		unlink(PARTIAL_FILE);
	if (!ret) {
		note_omitted(st->in.bundle, false);
		/* The copy that ran without being installed has done its work. */
		if (g_ram && appstore_has_package(g_ram, st->in.bundle))
			appstore_uninstall_package(g_ram, st->in.bundle, NULL, 0);
	}
	strcpy(st->in.last, st->p.last);
	if (ret && !st->in.msg[0] && st->locked)
		snprintf(st->in.msg, sizeof(st->in.msg), "%s", g_s.error);
	if (!*why)
		ret = package_outcome(ret, &st->in, g_job.upgrade,
		        g_job.head.title[0] ? g_job.head.title : st->title, why, len, g_job.launcher);
	if (st->locked)
		ram_relink();
	unlock();
	return ret;
}

bool fw89_store_update_broke(void) {
	return g_broke;
}

static uint32_t g_limit;

static bool fits_below(void) {
	lock();
	bool fits = mounted() && appstore_fits_below(&g_s, g_limit);
	unlock();
	return fits;
}

static int evacuate_job(char *why, size_t len) {
	lock();
	int ret = -EBUSY;
	if (!refuse_writes(why, len)) {
		uint32_t t0 = now_ms();
		ret = appstore_evacuate(&g_s, g_limit);
		if (ret)
			snprintf(why, len, "%s", g_s.error);
		syslog(ret ? LOG_WARNING : LOG_INFO, "store: packed below %08lx in %lu ms: %d%s%s\n",
		        (unsigned long)g_limit, (unsigned long)(now_ms() - t0), ret, ret ? " " : "",
		        ret ? why : "");
	}
	unlock();
	return ret;
}

int sdk_store_evacuate(uint32_t limit) {
	struct apps_piece p[APPS_AREA_MAX_PIECES];
	unsigned n = apps_area_pieces(p, APPS_AREA_MAX_PIECES);
	if (!n || p[n - 1].start + p[n - 1].size <= limit)
		return 1;
	if (atomic_load(&g_job_running))
		return -EBUSY;
	g_limit = limit;
	return job_start(JOB_EVACUATE, "", "", NULL);
}

/* Whether what is to be installed has room, known before anything is closed for it. Of a collection
 * only the sum is known, not what its packages replace. */
static int check_room(char *why, size_t len) {
	uint32_t room = UINT32_MAX;
	lock();
	if (mounted() && !g_job.head.packages)
		room = appstore_room(&g_s, g_job.head.name);
	unlock();
	if (g_job.head.size <= room)
		return 0;
	module_say(why, len, "store.no_space", g_job.head.title[0] ? g_job.head.title : g_job.head.name, 0,
	        NULL);
	syslog(LOG_WARNING, "store: %s needs %lu KiB, %lu are free\n", g_job.head.name,
	        (unsigned long)g_job.head.size / 1024, (unsigned long)room / 1024);
	return -ENOSPC;
}

static int job_work(char *why, size_t len) {
	bool remove = g_job.kind == FW89_STORE_JOB_UNINSTALL || g_job.kind == FW89_STORE_JOB_UNINSTALL_USERS;
	if (g_job.kind == FW89_STORE_JOB_RUN)
		return run_from_file(g_job.arg, why, len);
	if (g_job.kind == JOB_EVACUATE && !fits_below())
		return -ENOSPC;
	if (g_job.kind == FW89_STORE_JOB_UPDATE)
		return g_release ? update_job(why, len) : -EINVAL;
	if (g_job.streamed)
		return stream_job(why, len);
	bool memory = remove && job_in_memory();
	int ret = g_job.kind == FW89_STORE_JOB_INSTALL ? check_room(why, len) : 0;
	if (!ret)
		ret = memory ? close_memory(why, len) : close_targets(why, len);
	if (!ret)
		ret = wait_threads(memory, why, len);
	if (ret)
		return ret;
	if (g_job.kind == JOB_EVACUATE)
		return evacuate_job(why, len);
	if (remove)
		return uninstall(g_job.arg, g_job.kind == FW89_STORE_JOB_UNINSTALL_USERS, why, len);
	if (g_job.kind == FW89_STORE_JOB_RELINK)
		return relink_job(why, len);
	return install(g_job.arg, g_job.ram.data ? &g_job.ram : NULL, g_job.upgrade, g_job.head.title, why,
	        len, g_job.launcher);
}

static void *job_main(void *arg) {
	(void)arg;
	g_job.ret = job_work(g_job.why, sizeof(g_job.why));
	if (g_job.kind == FW89_STORE_JOB_UPDATE) {
		fw89_release_free(g_release);
		g_release = NULL;
	}
	free(g_stream);
	g_stream = NULL;
	fw89_download_free(&g_job.ram);
	if (g_job.kind != FW89_STORE_JOB_RUN)
		known_save();
	g_keep[0] = 0;
	unfinished_end();
	atomic_store(&g_job.ended, true);
	atomic_store(&g_job_running, false);
	return NULL;
}

static void read_job_head(const char *path, const struct fw89_download_buffer *ram) {
	int fd = ram ? -1 : open(path, O_RDONLY);
	if (!ram && fd < 0)
		return;
	if (ram || package_path(path))
		pkg_read_head(fd, 0, ram, &g_job.head);
	else
		elf_file_title(fd, g_job.head.title, sizeof(g_job.head.title));
	if (fd >= 0)
		close(fd);
}

static int job_start(
        int kind, const char *arg, const char *caller, const struct fw89_download_buffer *ram) {
	if (atomic_load(&g_job_running))
		return -EBUSY;
	if (strlen(arg) >= sizeof(g_job.arg))
		return -ENAMETOOLONG;
	if (!unfinished_begin())
		return -EBUSY;
	if (g_job.started) /* ended, never collected: its screen went away */
		pthread_join(g_job.thread, NULL);
	g_job.started = false;
	snprintf(g_keep, sizeof(g_keep), "%s", caller);
	g_job.upgrade = kind == JOB_APP_UPDATE;
	if (g_job.upgrade)
		kind = FW89_STORE_JOB_INSTALL;
	g_job.kind = kind;
	g_job.streamed = g_stream != NULL;
	g_broke = false;
	g_job.launcher[0] = 0;
	g_job.ram = ram ? *ram : (struct fw89_download_buffer){0};
	g_job.ret = 0;
	g_job.why[0] = 0;
	g_close.nclosed = 0;
	g_close.stopped = 0;
	char buf[APPSTORE_NAME_MAX + 1];
	snprintf(g_job.arg, sizeof(g_job.arg), "%s", arg);
	const char *member = strchr(arg, '\n');
	if (kind == FW89_STORE_JOB_RUN && member)
		snprintf(g_job.name, sizeof(g_job.name), "%s", member + 1);
	else if (kind == FW89_STORE_JOB_INSTALL || kind == FW89_STORE_JOB_RUN)
		stem(arg, g_job.name, sizeof(g_job.name));
	else
		snprintf(g_job.name, sizeof(g_job.name), "%s", bare_name(arg, buf, sizeof(buf)));
	g_job.head = (struct pkg_head){0};
	if ((kind == FW89_STORE_JOB_INSTALL && !g_job.streamed) ||
	        (kind == FW89_STORE_JOB_RUN && !member))
		read_job_head(arg, ram);
	atomic_store(&g_job_file, 0);
	atomic_store(&g_pr.step, -1);
	/* The last job's counts would show as this one's until it has its own. */
	atomic_store(&g_pr.all, 0);
	atomic_store(&g_pr.before, 0);
	atomic_store(&g_relink_bytes, 0);
	atomic_store(&g_cached, 0);
	atomic_store(&g_job.ended, false);
	atomic_store(&g_job_short, kind == FW89_STORE_JOB_RUN);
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
		g_job.ram = (struct fw89_download_buffer){0};
		atomic_store(&g_job_running, false);
		unfinished_end();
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
	if (receives()) {
		unsigned all = atomic_load(&g_job_file), done = atomic_load(&g_pr.read);
		*percent = all ? (unsigned)((uint64_t)done * 99 / all) : 0;
		int st = atomic_load(&g_pr.step);
		*step = fw89_tr(st >= ST_ROOM && st < ST_COUNT ? g_step_keys[st]
		                : done < all                    ? "market.checking"
		                                                : "market.applying");
		return atomic_load(&g_job.ended) ? 0 : 1;
	}
	int st;
	*percent = job_percent(&st);
	*step = fw89_tr(g_job.kind == FW89_STORE_JOB_RUN        ? "store.step_load"
	                : st >= 0                               ? g_step_keys[st]
	                : g_job.kind == FW89_STORE_JOB_INSTALL ? g_step_keys[ST_CHECK]
	                                                       : g_step_keys[ST_REMOVE]);
	return atomic_load(&g_job.ended) ? 0 : 1;
}

/* The job's size for the user, "" while there is none: the apps' written part and the whole of a
 * relink, or the installed file. */
static void job_size(char *buf, size_t len) {
	bool relink = g_job.kind == FW89_STORE_JOB_RELINK;
	uint32_t all = atomic_load(relink ? &g_relink_bytes : &g_job_file);
	bool update = receives();
	uint32_t done = atomic_load(update ? &g_pr.read : &g_pr.programmed);
	char whole[16], part[16];
	buf[0] = 0;
	if (!all || g_job.kind == FW89_STORE_JOB_UNINSTALL ||
	        g_job.kind == FW89_STORE_JOB_UNINSTALL_USERS)
		return;
	fw89_format_size(whole, sizeof(whole), all);
	fw89_format_size(part, sizeof(part), done < all ? done : all);
	snprintf(
	        buf, len, "%s%s%s", relink || update ? part : "", relink || update ? " / " : "", whole);
}

/* The download's speed and the time left, "" when the job receives nothing. */
static void job_rate(struct fw89_rate *rate, char *buf, size_t len) {
	uint32_t all = atomic_load(&g_job_file), cached = atomic_load(&g_cached);
	uint32_t done = atomic_load(&g_pr.read);
	buf[0] = 0;
	if (!receives() || done >= all || done <= cached)
		return;
	fw89_rate_add(rate, fw89_uptime_ms(), done - cached);
	fw89_rate_text(rate, all - done, buf, len);
}

int fw89_store_job_end(int *ret, char *why, size_t len) {
	if (!g_job.started)
		return -ENOENT;
	if (!atomic_load(&g_job.ended))
		return -EBUSY;
	pthread_join(g_job.thread, NULL);
	g_job.started = false;
	/* Even a failed batch may have added or removed some modules. */
	if (g_job.kind != FW89_STORE_JOB_RUN)
		atomic_fetch_add(&revision, 1);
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
	char names[256], stops[80];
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
	char names[352];
	const struct appstore_module *r[CLOSE_MAX];
	static char found[CLOSE_MAX][APPSTORE_NAME_MAX + 1]; /* not on the UI's stack */
	unsigned n = 0, mask = 0;
	if (enter()) {
		n = any_running(r, CLOSE_MAX);
		for (unsigned i = 0; i < n; i++)
			snprintf(found[i], sizeof(found[i]), "%s", r[i]->name);
		mask = held_by();
		unlock();
	}
	/* A video plays only in an installed app, which goes with the apps. */
	if (n)
		mask &= ~(1u << HOLD_VIDEO);
	char apps[256], stops[80];
	name_list(found[0], n, sizeof(found[0]), true, apps, sizeof(apps));
	unsigned nstops = hold_list(mask, stops, sizeof(stops));
	snprintf(names, sizeof(names), "%s%s%s", apps, n && nstops ? ", " : "", stops);
	module_say(text, len,
	        nstops ? "store.stops_these" : n ? "store.closes_these" : "store.closes_all", names, 0,
	        NULL);
	return n + nstops;
}

unsigned fw89_store_uninstall_text(const char *what, char *text, size_t len) {
	char list[200], buf[APPSTORE_NAME_MAX + 1];
	const char *name = bare_name(what, buf, sizeof(buf));
	unsigned n = fw89_store_users(what, list, sizeof(list));
	bool memory = false;
	if (enter()) {
		memory = names_memory(name, names_package(what, name));
		unlock();
	}
	size_t o = 0;
	/* First what the user has to decide: it may scroll. */
	if (n) {
		module_say(text, len, "store.users", list, 0, NULL);
		o = strlen(text);
		snprintf(text + o, len - o, "\n");
		o = strlen(text);
	}
	if (memory) {
		snprintf(text + o, len - o, "%s", fw89_tr("store.remove_text"));
		return n;
	}
	fw89_store_close_note(text + o, len - o);
	return n;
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
	const struct appstore_module *m = any_find(name);
	if (m && m->state == APPSTORE_STALE && store_of(m) == g_ram) {
		appstore_relink(g_ram);
		m = any_find(name);
	}
	g_times.find_us = (uint32_t)(cpu_time_us() - t0);
	if (!m) {
		module_say(why, len, "program.cant_read", name, 0, NULL);
		ret = -ENOENT;
	} else if (m->kind != kind) {
		say_title(why, len,
		        m->kind == FW89_MODULE_LIBRARY ? "program.library"
		        : kind == FW89_MODULE_UI       ? "program.not_app"
		                                       : "program.not_console",
		        name, NULL);
		ret = -ENOEXEC;
	} else if (m->state != APPSTORE_READY) {
		module_say(why, len,
		        m->state == APPSTORE_WAITING ? "store.waiting"
		        : m->state == APPSTORE_STALE ? "store.stale"
		        : *m->missing                ? "store.rebuild"
		                                     : "store.other_firmware",
		        module_title(m) ? module_title(m) : name, (long)(relink_room(m) / 1024 + 1), m->missing);
		ret = -ENOEXEC;
	} else if (take_late(m)) {
		/* A thread it left still runs: the RAM stays, for a fresh start. */
		appstore_reset(store_of(m), m);
	} else if (m->opened) {
		say_title(why, len, "store.already", name, NULL);
		ret = -EBUSY;
	} else {
		ret = appstore_open(store_of(m), m);
		if (ret)
			module_say(why, len, ret == -ENOMEM ? "program.no_memory" : "program.cant_start",
			        module_title(m) ? module_title(m) : name,
			        (long)((m->data_size + m->hot_size) / 1024 + 1), NULL);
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
	/* The UI thread doesn't wait for a package on its way into memory: the store's owner closes it. */
	if (put_late(handle)) {
		if (enter())
			unlock();
		return;
	}
	lock();
	appstore_close(store_of(handle), handle);
	unlock();
}

static bool id_in(const struct appstore *s, uint32_t addr, char id[MODULE_ID_SIZE]) {
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (m->opened <= 0 ||
		        (addr - m->code >= m->code_size && addr - m->hot_va >= m->hot_size))
			continue;
		snprintf(id, MODULE_ID_SIZE, "%s", m->kind == APPSTORE_LIBRARY ? m->bundle : m->name);
		return true;
	}
	return false;
}

/* Not under the lock, which a job may hold for long: an open module's record stays as it is. */
bool store_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]) {
	return (g_ok && id_in(&g_s, addr, id)) || (g_ram && id_in(g_ram, addr, id));
}

#else /* host builds: no apps area */
void sdk_store_make_room(const char *keep, bool (*enough)(void *ctx), void *ctx) {
	(void)keep;
	(void)enough;
	(void)ctx;
}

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

bool fw89_store_widgets(fw89_widget_visitor visit) {
	(void)visit;
	return true;
}

bool fw89_store_handler(const char *ext, char *name, size_t len) {
	(void)ext;
	(void)name;
	(void)len;
	return false;
}

bool fw89_store_has(const char *name) {
	(void)name;
	return false;
}

int fw89_store_find(const char *name) {
	(void)name;
	return -ENOENT;
}

uint32_t fw89_store_needs(const char *path) {
	(void)path;
	return 0;
}

bool fw89_store_is_library(const char *path) {
	(void)path;
	return false;
}

int fw89_store_title(const char *what, char *out, size_t len) {
	(void)what;
	(void)out;
	(void)len;
	return -ENOENT;
}

int fw89_store_library(int index, unsigned k, char *name, size_t len) {
	(void)index;
	(void)k;
	(void)name;
	(void)len;
	return 0;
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

unsigned fw89_store_users(const char *arg, char *list, size_t len) {
	(void)arg;
	if (len)
		list[0] = 0;
	return 0;
}

unsigned fw89_store_uninstall_text(const char *what, char *text, size_t len) {
	(void)what;
	return fw89_store_close_note(text, len);
}

int fw89_store_members(const char *path, struct fw89_store_member **out) {
	(void)path;
	*out = NULL;
	return 0;
}

const char *fw89_store_ran(int *kind) {
	*kind = 0;
	return "";
}

static int job_start(
        int kind, const char *arg, const char *caller, const struct fw89_download_buffer *ram) {
	(void)kind, (void)arg, (void)caller, (void)ram;
	return -ENODEV;
}

int sdk_store_evacuate(uint32_t limit) {
	(void)limit;
	return 1;
}

int fw89_store_job_get(char *name, size_t nlen, unsigned *percent, const char **step) {
	(void)name, (void)nlen, (void)percent, (void)step;
	return -ENOENT;
}

static void job_size(char *buf, size_t len) {
	if (len)
		buf[0] = 0;
}

static void job_rate(struct fw89_rate *rate, char *buf, size_t len) {
	(void)rate, (void)len;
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
	return job_start(kind, arg, "", NULL);
}

/* --- A job with a progress dialog -------------------------------------------------------------- */

#ifdef __NuttX__
/* Only an interactive install offers home selection. Opening the same module for
   preview uses normal app navigation and leaves the saved home untouched. */
static fw89_screen *offered_to;
static char offered_id[APPSTORE_NAME_MAX + 1];

static void home_chosen(fw89_screen *s, int choice) {
	if (s != offered_to)
		return;
	offered_to = NULL;
	if (choice < 0)
		return;
	struct fw89_store_item item;
	int index = fw89_store_find(offered_id);
	if (index < 0 || fw89_store_item(index, &item) || item.memory || !item.launcher ||
	        item.state != FW89_STORE_READY || strcmp(item.name, offered_id)) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	if (choice == 0) {
		char path[80], why[160];
		snprintf(path, sizeof(path), "/app/bin/%s", offered_id);
		if (fw89_app_start_from_file(path, NULL, why, sizeof(why)))
			fw89_error_show(why);
	} else if (choice == 1 && fw89_launcher_select(offered_id)) {
		fw89_error_show(fw89_tr("tools.failed"));
	}
}

static void offer_home(fw89_screen *s) {
	if (g_job.kind != FW89_STORE_JOB_INSTALL || !g_job.launcher[0] ||
	        !strcmp(g_job.launcher, fw89_launcher_selected()))
		return;
	const char *choices[] = {fw89_tr("files.preview"), fw89_tr("ui.use_launcher")};
	snprintf(offered_id, sizeof(offered_id), "%s", g_job.launcher);
	offered_to = s;
	fw89_sheet(s, fw89_tr("ui.launcher"), choices, 2, 0, home_chosen);
}
#endif

static void forget_screen(void) {
	g_run.s = NULL;
	g_run.done = NULL;
	if (g_run.stage) {
		g_run.given_up = true;
		atomic_store(&g_stop, true);
	}
}

void sdk_store_going_off(void) {
	atomic_store(&g_stop, true);
}

void sdk_store_screen_closed(fw89_screen *s, fw89_screen *below) {
#ifdef __NuttX__
	if (s == offered_to)
		offered_to = NULL;
#endif
	if (g_run.s != s)
		return;
	if (below && g_run.kind == FW89_STORE_JOB_UPDATE) {
		g_run.s = below;
		g_run.hidden = true;
	} else
		forget_screen();
}

/* An update and its cancelling still tell their screen how they ended. */
void sdk_store_progress_hidden(fw89_screen *s) {
	if (g_run.s != s)
		return;
	g_run.hidden = true;
	if (g_run.kind != FW89_STORE_JOB_UPDATE && g_run.kind != JOB_APP_UPDATE &&
	        g_run.kind != FW89_STORE_JOB_RELINK)
		forget_screen();
}

/* What the progress shows for the job's NAME. */
static const char *run_label(const char *name) {
	return g_run.title[0] && (g_run.temporary || !strcmp(name, g_run.name)) ? g_run.title : name;
}

static void run_poll(void *ctx) {
	(void)ctx;
	char name[48], why[FW89_STORE_TEXT_SIZE] = "";
	unsigned pct = 0;
	const char *step = "";
	if (fw89_store_job_get(name, sizeof(name), &pct, &step) == 1) {
		if (pct > g_run.shown)
			g_run.shown = pct;
		if (g_run.s && !g_run.hidden) {
			char size[48], rate[64];
			job_size(size, sizeof(size));
			job_rate(&g_run.rate, rate, sizeof(rate));
			const char *label = run_label(name);
#ifdef __NuttX__
			if (g_job.kind == FW89_STORE_JOB_UPDATE && rate[0])
				label = step;
#endif
			fw89_progress_update(g_run.s, label, rate[0] ? rate : step, g_run.shown,
			        size[0] ? size : NULL);
		}
		return;
	}
	int ret = -EIO;
	fw89_timer_stop(g_run.poll);
	g_run.poll = 0;
	fw89_store_job_end(&ret, why, sizeof(why));
	bool temporary = g_run.temporary != NULL;
	if (temporary) {
		unlink(g_run.temporary);
		free(g_run.temporary);
		g_run.temporary = NULL;
	}
	char titled[sizeof(g_run.title) + sizeof(why)];
	const char *said = why;
	if (g_run.given_up) {
		if (!ret)
			fw89_release_cancel();
		fw89_toast_show(fw89_tr("market.cancelled"), FW89_ICON_CHECK);
		return;
	}
	const char *at = g_run.title[0] ? strstr(why, g_run.name) : NULL;
	if (at && (at == why || temporary)) {
		snprintf(titled, sizeof(titled), "%.*s%s%s", (int)(at - why), why, g_run.title,
		        at + strlen(g_run.name));
		said = titled;
	}
	fw89_screen *s = g_run.s;
	g_run.s = NULL;
	if (s) {
		if (!g_run.hidden)
			fw89_progress_dialog_close(s);
#ifdef __NuttX__
		if (!ret && !g_run.hidden)
			offer_home(s);
#endif
		if (g_run.done) {
			g_run.done(s, ret, said);
			return;
		}
	}
	if (ret)
		fw89_error_show(said);
	else
		fw89_toast_show(said, FW89_ICON_CHECK);
}

static bool removes(int kind) {
	return kind == FW89_STORE_JOB_UNINSTALL || kind == FW89_STORE_JOB_UNINSTALL_USERS;
}

static void stream_cancelled(fw89_screen *s) {
	(void)s;
	g_run.hidden = true;
	atomic_store(&g_stop, true);
}

static void show_progress(fw89_screen *s) {
	char name[48];
	unsigned pct;
	const char *step = "";
	g_run.hidden = false;
	fw89_store_job_get(name, sizeof(name), &pct, &step);
	fw89_progress_dialog_show(s, removes(g_run.kind) ? FW89_ICON_TRASH : FW89_ICON_SQUARES_FOUR,
	        fw89_tr(g_run.kind == FW89_STORE_JOB_UPDATE    ? "market.updates"
	                : g_run.kind == JOB_APP_UPDATE         ? "store.updating"
	                : g_run.kind == FW89_STORE_JOB_INSTALL ? "store.installing"
	                : g_run.kind == FW89_STORE_JOB_RELINK  ? "store.relink_title"
	                : g_run.kind == FW89_STORE_JOB_RUN     ? "store.loading"
	                                                       : "store.uninstalling"),
	        g_run.streamed ? stream_cancelled : sdk_store_progress_hidden);
	fw89_progress_update(s, run_label(name), step, g_run.shown, NULL);
}

static int store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why),
        const struct fw89_download_buffer *ram) {
	char why[160];
	fw89_app *app = s ? fw89_screen_app(s) : NULL;
	const struct fw89_app_definition *def = app ? fw89_app_get_definition(app) : NULL;
	const char *caller = def && def->id ? def->id : "";
	if (g_run.poll <= 0) {
		g_run.title[0] = 0;
		if (removes(kind) && !fw89_store_title(arg, g_run.title, sizeof(g_run.title))) {
			char buf[sizeof(g_run.name)];
			snprintf(g_run.name, sizeof(g_run.name), "%s", bare_name(arg, buf, sizeof(buf)));
		}
	}
	/* Not the app's timer: the job is collected even if the app ends meanwhile. */
	int poll = g_run.poll ? 0 : fw89_timer_start_repeating(NULL, 100, run_poll, NULL);
	int ret = g_run.poll ? -EBUSY : poll < 0 ? poll : job_start(kind, arg, caller, ram);
	if (ret) {
		if (poll > 0)
			fw89_timer_stop(poll);
		module_say(why, sizeof(why), ret == -EBUSY ? "store.busy" : "store.failed", arg, 0,
		        reason(ret));
		fw89_error_show(why);
		return ret;
	}
	g_run.s = s;
	g_run.poll = poll;
	g_run.kind = kind;
	g_run.stage = g_run.given_up = g_run.streamed = false;
#ifdef __NuttX__
	g_run.streamed = g_job.streamed;
#endif
	g_run.shown = 0;
	g_run.rate = (struct fw89_rate){0};
	g_run.done = done;
	show_progress(s);
	return 0;
}

int fw89_store_run(fw89_screen *s, int kind, const char *arg,
        void (*done)(fw89_screen *s, int ret, const char *why)) {
	return store_run(s, kind, arg, done, NULL);
}

static int install_download(fw89_screen *s, const char *path, const char *title,
        const struct fw89_download_buffer *ram, bool upgrade,
        void (*done)(fw89_screen *, int, const char *));

#ifdef __NuttX__
int fw89_release_run(fw89_screen *s, struct fw89_release *update, const char *title,
        void (*done)(fw89_screen *, int, const char *)) {
	if (atomic_load(&g_job_running) || g_run.poll > 0)
		return -EBUSY;
	char commit[sizeof(update->r.commit)];
	strcpy(commit, update->r.commit);
	const bool stage = update->r.firmware;
	atomic_store(&g_stop, false);
	update->stop = &g_stop;
	g_release = update;
	int ret = store_run(s, FW89_STORE_JOB_UPDATE, commit, done, NULL);
	if (ret) {
		g_release = NULL;
		return ret;
	}
	/* The job owns UPDATE now. */
	g_run.stage = stage;
	snprintf(g_run.name, sizeof(g_run.name), "%s", commit);
	snprintf(g_run.title, sizeof(g_run.title), "%s", title);
	fw89_progress_update(s, title, "", 0, NULL);
	return 0;
}

const char *fw89_release_running(void) {
	return g_run.poll > 0 && g_run.kind == FW89_STORE_JOB_UPDATE && !g_run.given_up ? g_run.title
	                                                                                : NULL;
}

int fw89_release_show(fw89_screen *s, void (*done)(fw89_screen *, int, const char *)) {
	if (!fw89_release_running())
		return -ENOENT;
	g_run.s = s;
	g_run.done = done;
	show_progress(s);
	return 0;
}

int fw89_store_install_stream(fw89_screen *s, const struct url *url, const char *sha, uint32_t size,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *)) {
	if (!size || size > PKG_MAX || strlen(sha) != 64)
		return -EINVAL;
	if (!atomic_load(&g_job_running)) {
		/* The reader, an erase block and a record's tables, beside what TLS and the UI need. */
		const size_t work = 256 * 1024 + sdk_release_workspace();
		struct mallinfo mi = mallinfo();
		struct stream *st = calloc(1, sizeof(*st));
		if (!st || (size_t)mi.mxordblk < work || (size_t)mi.fordblks < work + 512 * 1024) {
			free(st);
			return -ENOMEM;
		}
		st->p = (struct sdk_package_stream){.url = *url, .bytes = size, .stop = &g_stop,
		        .received = received_block, .accept = stream_accept, .writing = stream_writes};
		strcpy(st->p.sha, sha);
		st->in.to = &g_s;
		snprintf(st->title, sizeof(st->title), "%s", title);
		atomic_store(&g_stop, false);
		g_stream = st;
	}
	int ret = install_download(s, STORE_PACKAGE, title, NULL, upgrade, done);
	if (ret && !atomic_load(&g_job_running)) {
		free(g_stream);
		g_stream = NULL;
	}
	return ret;
}
#else
int fw89_store_install_stream(fw89_screen *s, const struct url *url, const char *sha, uint32_t size,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *)) {
	(void)url;
	(void)sha;
	(void)size;
	return install_download(s, STORE_PACKAGE, title, NULL, upgrade, done);
}
bool fw89_store_update_broke(void) {
	return false;
}
#endif

static int install_download(fw89_screen *s, const char *path, const char *title,
        const struct fw89_download_buffer *ram, bool upgrade,
        void (*done)(fw89_screen *, int, const char *)) {
	int ret = store_run(s, upgrade ? JOB_APP_UPDATE : FW89_STORE_JOB_INSTALL, path, done, ram);
	if (!ret) {
		char buf[sizeof(g_run.name)];
		snprintf(g_run.name, sizeof(g_run.name), "%s",
		        bare_name(fw89_path_file_name(path), buf, sizeof(buf)));
		snprintf(g_run.title, sizeof(g_run.title), "%s", title);
		if (s)
			fw89_progress_update(s, title, "", 0, NULL);
	}
	return ret;
}

int fw89_store_install_ram(fw89_screen *s, const struct fw89_download_buffer *ram,
        const char *title, bool upgrade, void (*done)(fw89_screen *, int, const char *)) {
	if (!ram->data || !ram->size || ram->size > PKG_MAX || ram->size > ram->capacity)
		return -EINVAL;
	/* Same fallback bundle name as a temporary file for packages without a manifest. */
	return install_download(s, STORE_PACKAGE, title, ram, upgrade, done);
}

int fw89_store_install_temporary(fw89_screen *s, const char *path, bool upgrade,
        void (*done)(fw89_screen *, int, const char *)) {
	char *copy = strdup(path);
	if (!copy)
		return -ENOMEM;
	char title[sizeof(g_run.title)];
	if (fw89_store_title(path, title, sizeof(title)))
		snprintf(title, sizeof(title), "%s", fw89_tr("store.package"));
	int ret = install_download(s, path, title, NULL, upgrade, done);
	if (ret)
		free(copy);
	else
		g_run.temporary = copy;
	return ret;
}

bool fw89_store_running(void) {
	return g_run.poll > 0;
}
