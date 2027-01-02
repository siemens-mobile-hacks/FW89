/* SPDX-License-Identifier: MIT */
/*
 * /data and /card for the walks of the Files app (test/ui/files-onto.walk): two folders under
 * DISK_MODEL_DIR (or $DISK_MODEL_DIR), with the drives' ways: a taken name is refused by rename(),
 * nothing is renamed from one drive to the other, folders list by name. "ui disk ..." sets them up:
 *   tree              Trips on both drives: a, b, c, k in both (k is a folder on the phone), new and
 *                     sub/d on the card only, kept on the phone only; Big, 20 KiB on the card and 40
 *                     on the phone; note.txt on both
 *   many              Many on both drives: on the card the folder Sub (s1.txt, s2.txt) and a.txt to
 *                     f.txt, d.txt write-protected; on the phone Sub/s1.txt, a.txt and b.txt
 *   lose PATH         another program deletes the file or folder; put PATH TEXT: or writes a file
 *   grow PATH KIB     the file's size
 *   photo NAME PATH MINUTE  puts test/ui/pictures/NAME there, taken at that minute
 *   config            the drive Config is there, empty
 *   favorite N PATH   writes PATH over favorite N (from 0) in the settings Files has saved
 *   space DRIVE KIB   what is free on phone or card; "-" as much as needed
 *   fail WHAT N       the Nth write (or unlink, rename, list: an entry of a folder) from now fails,
 *                     writes with "no room"; 0: none
 *   hold 1|0          a worker waits before its next write or folder, or goes on
 *   has PATH TEXT     the file holds TEXT; none PATH: nothing is there (_ is a space in all)
 *   bt on|off         a radio with one paired phone that takes files; bt hold N: its Nth transfer
 *                     stays at 0 % (0: goes on); bt decline N: is refused;
 *                     bt away N: nobody answers
 *   jar PATH NAME VERSION  a MIDlet of that name in a jar of 2 KiB; run PATH: it runs, until Files
 *                     closes it
 *   package PATH app|library  a .pkg89 with an app or with libraries only, and a phone that installs
 *                     them
 *   sent N            for "until": N files went over
 *   settled           for "until": no copy runs, or it asks something
 *   pause             a copy stops after its first bytes until it is cancelled (fop.c, PAUSE_FILE)
 *   ended             for "until": nothing holds up a switch-off (safefile/unfinished.h)
 */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/fop.h>
#include <fw89/system/store.h>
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

#include <fw89/bluetooth.h>
#include <fw89/fw89.h>
#include <fw89/system/jars.h>
#include <safefile/unfinished.h>
#include <ui/core.h>

#include "../../../apps/files/files.h"
#include "sdk_port.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t room[3]; /* 0: enough */
static int fail_write, fail_unlink, fail_rename, fail_list;
static atomic_bool held;
static pthread_t ui_thread;

static const char *root(void) {
	const char *env = getenv("DISK_MODEL_DIR");
	return env ? env : DISK_MODEL_DIR;
}

/* 0 /data, 1 /card, 2 /config, -1 none of them */
static int drive(const char *path) {
	static const char *const at[] = {"/data", "/card", "/config"};
	for (int i = 0; i < 3; i++)
		if (fw89_path_is_within(path, at[i]))
			return i;
	return -1;
}

static const char *real(char buf[1024], const char *path) {
	if (drive(path) < 0)
		return path;
	snprintf(buf, 1024, "%s%s", root(), path);
	return buf;
}

static bool countdown(int *n) {
	pthread_mutex_lock(&lock);
	bool now = *n > 0 && --*n == 0;
	pthread_mutex_unlock(&lock);
	return now;
}

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
	char p[1024];
	va_list ap;
	va_start(ap, flags);
	mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
	va_end(ap);
	return __real_open(real(p, path), flags, mode);
}

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
	char p[1024];
	return __real_fopen(real(p, path), mode);
}

int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st) {
	char p[1024];
	return __real_stat(real(p, path), st);
}

int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st) {
	char p[1024];
	return __real_lstat(real(p, path), st);
}

int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode) {
	char p[1024];
	return __real_mkdir(real(p, path), mode);
}

int __real_rmdir(const char *path);
int __wrap_rmdir(const char *path) {
	char p[1024];
	return __real_rmdir(real(p, path));
}

int __real_unlink(const char *path);
int __wrap_unlink(const char *path) {
	char p[1024];
	if (drive(path) >= 0 && countdown(&fail_unlink)) {
		errno = EIO;
		return -1;
	}
	return __real_unlink(real(p, path));
}

ssize_t __real_write(int fd, const void *buf, size_t len);
static void wait_held(void) {
	while (atomic_load(&held) && !pthread_equal(pthread_self(), ui_thread))
		usleep(1000);
}
ssize_t __wrap_write(int fd, const void *buf, size_t len) {
	wait_held();
	if (countdown(&fail_write)) {
		errno = ENOSPC;
		return -1;
	}
	return __real_write(fd, buf, len);
}

int __wrap_fsync(int fd) {
	(void)fd;
	return 0;
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	char a[1024], b[1024];
	struct stat st;
	if (drive(from) >= 0) {
		if (drive(from) != drive(to)) {
			errno = EXDEV;
			return -1;
		}
		if (countdown(&fail_rename)) {
			errno = EIO;
			return -1;
		}
		if (__real_stat(real(b, to), &st) == 0) {
			errno = EEXIST;
			return -1;
		}
	}
	return __real_rename(real(a, from), real(b, to));
}

static struct listing {
	DIR *d;
	struct dirent **e;
	int n, i;
} open_dirs[16];

static struct listing *listing(DIR *d) {
	for (unsigned i = 0; i < 16; i++)
		if (open_dirs[i].d == d)
			return &open_dirs[i];
	return NULL;
}

static int by_name(const struct dirent **a, const struct dirent **b) {
	return strcmp((*a)->d_name, (*b)->d_name);
}

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path) {
	char p[1024];
	wait_held();
	DIR *d = __real_opendir(real(p, path));
	if (!d || drive(path) < 0)
		return d;
	pthread_mutex_lock(&lock);
	struct listing *l = listing(NULL);
	if (l) {
		l->d = d;
		l->i = 0;
		l->n = scandir(p, &l->e, NULL, by_name);
	}
	pthread_mutex_unlock(&lock);
	return d;
}

struct dirent *__real_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d) {
	pthread_mutex_lock(&lock);
	struct listing *l = listing(d);
	struct dirent *e = !l ? NULL : l->i < l->n ? l->e[l->i++] : NULL;
	pthread_mutex_unlock(&lock);
	if (l && countdown(&fail_list)) {
		errno = EIO;
		return NULL;
	}
	return l ? e : __real_readdir(d);
}

int __real_closedir(DIR *d);
int __wrap_closedir(DIR *d) {
	pthread_mutex_lock(&lock);
	struct listing *l = listing(d);
	if (l) {
		for (int i = 0; i < l->n; i++)
			free(l->e[i]);
		if (l->n >= 0)
			free(l->e);
		l->d = NULL;
	}
	pthread_mutex_unlock(&lock);
	return __real_closedir(d);
}

bool __wrap_fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	int d = drive(dir);
	*total = 64ull << 20;
	*avail = d >= 0 && room[d] ? room[d] : 32ull << 20;
	if (unit)
		*unit = 1024;
	return true;
}

/* --- A radio that sends files --------------------------------------------------------------- */

static struct {
	bool on, asked;
	int hold, decline, away, started, sent, busy;
} bt;

bool __wrap_fw89_bluetooth_is_supported(void) {
	return bt.on;
}

void __wrap_fw89_bluetooth_get_radio_status(struct fw89_bluetooth_radio_status *out) {
	*out = (struct fw89_bluetooth_radio_status){.state = bt.on ? FW89_BT_READY : FW89_BT_OFF};
}

void __wrap_fw89_bluetooth_details(struct fw89_bluetooth_details *out) {
	*out = (struct fw89_bluetooth_details){0};
}

unsigned __wrap_fw89_bluetooth_bonds(char *out, unsigned size) {
	(void)size;
	strcpy(out, "02:00:00:00:00:02");
	return 1;
}

int __wrap_fw89_bluetooth_preferences(const char *address, int change, unsigned *last,
        unsigned *used, unsigned *reported, char *name, unsigned size) {
	(void)address, (void)change, (void)last, (void)used;
	*reported = FW89_BT_HAS_PUSH;
	snprintf(name, size, "Anna's phone");
	return 0;
}

int __wrap_fw89_bluetooth_start(
        const char *address, unsigned mode, const char *path, unsigned session) {
	struct stat st;
	(void)address, (void)session;
	/* The connection of the file before is still closing. */
	if (bt.started && bt.busy++ < 2)
		return -EBUSY;
	if (mode != FW89_BT_PUSH || stat(path, &st))
		abort();
	bt.busy = 0;
	bt.asked = false;
	return ++bt.started;
}

int __wrap_fw89_bluetooth_transfer(unsigned id, bool cancel) {
	if ((int)id != bt.started || cancel)
		return -ECANCELED;
	if (bt.decline == (int)id)
		return -EPERM;
	if (bt.away == (int)id)
		return -ETIMEDOUT;
	if (bt.hold == (int)id)
		return 0;
	if (!bt.asked) {
		bt.asked = true;
		return 50;
	}
	bt.sent++;
	return 100;
}

/* --- Packages ------------------------------------------------------------------------------- */

static char package[256];
static bool library;

bool __wrap_fw89_store_available(void);
bool __wrap_fw89_store_available(void) {
	return package[0];
}

bool __wrap_fw89_store_is_library(const char *path);
bool __wrap_fw89_store_is_library(const char *path) {
	return library && !strcmp(path, package);
}

/* --- Java ----------------------------------------------------------------------------------- */

static char runs[256];

bool __wrap_java_running(char *path, size_t len) {
	snprintf(path, len, "%s", runs);
	return runs[0];
}

int __wrap_java_end(const char *path) {
	if (!strcmp(path, runs))
		runs[0] = 0;
	return 0;
}

static size_t le(uint8_t *p, uint32_t v, int n) {
	for (int i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> 8 * i);
	return (size_t)n;
}

/* A zip with nothing but the manifest, stored, and a comment's worth of zeros before it. */
static int jar(const char *path, const char *name, const char *version) {
	static const char file[] = "META-INF/MANIFEST.MF";
	enum { AT = 2048, N = sizeof(file) - 1 };
	uint8_t z[AT + 1024] = {0}, *p = z + AT;
	char mf[300], real_path[1024];
	int n = snprintf(mf, sizeof(mf),
	        "MIDlet-Name: %s\r\nMIDlet-Vendor: FW89\r\nMIDlet-Version: %s\r\nMIDlet-1: A, , A\r\n", name,
	        version);
	le(p, 0x04034b50, 4);
	le(p + 18, (uint32_t)n, 4);
	le(p + 22, (uint32_t)n, 4);
	le(p + 26, N, 2);
	memcpy(p + 30, file, N);
	memcpy(p + 30 + N, mf, (size_t)n);
	uint8_t *dir = p + 30 + N + n, *end = dir + 46 + N;
	le(dir, 0x02014b50, 4);
	le(dir + 20, (uint32_t)n, 4);
	le(dir + 24, (uint32_t)n, 4);
	le(dir + 28, N, 2);
	le(dir + 42, AT, 4);
	memcpy(dir + 46, file, N);
	le(end, 0x06054b50, 4);
	le(end + 10, 1, 2);
	le(end + 12, 46 + N, 4);
	le(end + 16, (uint32_t)(dir - z), 4);
	real(real_path, path);
	for (char *c = real_path + strlen(root()) + 1; (c = strchr(c, '/')); c++) {
		*c = 0;
		__real_mkdir(real_path, 0755);
		*c = '/';
	}
	FILE *f = __real_fopen(real_path, "wb");
	bool ok = f && fwrite(z, 1, (size_t)(end + 22 - z), f) == (size_t)(end + 22 - z);
	return f && fclose(f) == 0 && ok ? 0 : -1;
}

/* The Java app: the path it was opened with. */
static char opened[256];
static fw89_screen *java;

static void java_build(fw89_screen *s) {
	fw89_screen_set_title(s, opened);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static int java_create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "run", .build = java_build};
	java = fw89_screen_push(app, &def, NULL);
	return java ? 0 : -1;
}

static void java_open(fw89_app *app, const char *arg) {
	(void)app;
	snprintf(opened, sizeof(opened), "%s", arg);
	fw89_screen_rebuild(java);
}

const struct fw89_app_definition fw89_app_j2me = {.id = "j2me",
        .name = "apps.java",
        .hidden_in_menu = true,
        .create = java_create,
        .open = java_open};

/* --- The commands --------------------------------------------------------------------------- */

static void put(const char *path, const char *text) {
	char p[1024];
	FILE *f = __real_fopen(real(p, path), "wb");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void tree(void) {
	static const char *const dirs[] = {
	        "/data", "/card", "/data/Trips", "/card/Trips", "/card/Trips/sub", "/data/Trips/k",
	        "/data/Big", "/card/Big"};
	static const char *const files[][2] = {{"/card/Trips/a.txt", "new a"},
	        {"/card/Trips/b.txt", "new b"}, {"/card/Trips/c.txt", "new c"}, {"/card/Trips/k", "new k"},
	        {"/card/Trips/new.txt", "new"}, {"/card/Trips/sub/d.txt", "new d"},
	        {"/data/Trips/a.txt", "old a"}, {"/data/Trips/b.txt", "old b"},
	        {"/data/Trips/c.txt", "old c"}, {"/data/Trips/k/in.txt", "old in"},
	        {"/data/Trips/kept.txt", "kept"}, {"/card/note.txt", "new note"},
	        {"/data/note.txt", "old note"}, {"/data/What?.txt", "x"},
	        {"/data/Big/old.txt", "old"}};
	char cmd[3200], p[1024];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s/data' '%s/card' '%s/config' '%s/own'", root(), root(), root(),
	        root());
	if (system(cmd) != 0)
		return;
	__real_mkdir(root(), 0755);
	for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
		__real_mkdir(real(p, dirs[i]), 0755);
	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		put(files[i][0], files[i][1]);
	FILE *f = __real_fopen(real(p, "/card/Big/new.bin"), "wb");
	if (f && ftruncate(fileno(f), 20 << 10) == 0)
		fclose(f);
	f = __real_fopen(real(p, "/data/Big/old.bin"), "wb");
	if (f && ftruncate(fileno(f), 40 << 10) == 0)
		fclose(f);
	room[0] = room[1] = 0;
	/* Beside the drives, whose pictures show what is on them. */
	static char own[1024];
	snprintf(own, sizeof(own), "%s/own", root());
	sdk_port_set_dirs(own, own);
}

static void many(void) {
	static const char *const dirs[] = {"/card/Many", "/card/Many/Sub", "/data/Many", "/data/Many/Sub"};
	static const char *const files[][2] = {{"/card/Many/Sub/s1.txt", "new s1"},
	        {"/card/Many/Sub/s2.txt", "new s2"}, {"/card/Many/a.txt", "new a"},
	        {"/card/Many/b.txt", "new b"}, {"/card/Many/c.txt", "new c"},
	        {"/card/Many/d.txt", "new d"}, {"/card/Many/e.txt", "new e"},
	        {"/card/Many/f.txt", "new f"}, {"/data/Many/Sub/s1.txt", "old s1"},
	        {"/data/Many/a.txt", "old a"}, {"/data/Many/b.txt", "old b"}};
	char p[1024];
	tree();
	for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
		__real_mkdir(real(p, dirs[i]), 0755);
	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		put(files[i][0], files[i][1]);
	chmod(real(p, "/card/Many/d.txt"), 0444);
}

static int has(const char *path, const char *want) {
	char buf[64] = "", p[1024];
	FILE *f = __real_fopen(real(p, path), "rb");
	if (f) {
		buf[fread(buf, 1, sizeof(buf) - 1, f)] = 0;
		fclose(f);
		if (!strcmp(buf, want))
			return 0;
	}
	printf("disk: FAIL %s holds \"%s\"%s, not \"%s\"\n", path, buf, f ? "" : " (missing)", want);
	return -1;
}

static int photo(const char *name, const char *path, int minute) {
	char from[1024], to[1024], cmd[4096];
	real(to, path);
	snprintf(from, sizeof(from), "%s/%s", TEST_PICTURES, name);
	snprintf(cmd, sizeof(cmd), "mkdir -p \"$(dirname '%s')\" && cp '%s' '%s'", to, from, to);
	struct timespec when[2] = {{1796000000 + minute * 60, 0}, {1796000000 + minute * 60, 0}};
	return system(cmd) || utimensat(AT_FDCWD, to, when, 0) ? -1 : 0;
}

static int command(fw89_app *app, int argc, char *argv[]) {
	char p[1024];
	struct stat st;
	(void)app;
	for (int i = 1; i < argc; i++)
		for (char *c = argv[i]; *c; c++)
			if (*c == '_')
				*c = ' ';
	if (argc == 4 && !strcmp(argv[0], "photo"))
		return photo(argv[1], argv[2], atoi(argv[3]));
	if (!strcmp(argv[0], "tree")) {
		tree();
		return 0;
	}
	if (argc == 3 && !strcmp(argv[0], "favorite")) {
		struct favorite v = {0};
		snprintf(p, sizeof(p), "%s/own/files/prefs", root());
		snprintf(v.path, sizeof(v.path), "%s", argv[2]);
		strcpy(v.name, "bad");
		long at = (long)(offsetof(struct files_prefs, favorites) + atoi(argv[1]) * sizeof(v));
		FILE *f = __real_fopen(p, "r+b");
		int r = f && !fseek(f, at, SEEK_SET) && fwrite(&v, sizeof(v), 1, f) == 1 ? 0 : -1;
		if (f)
			fclose(f);
		return r;
	}
	if (!strcmp(argv[0], "config"))
		return __real_mkdir(real(p, "/config"), 0755);
	if (!strcmp(argv[0], "many")) {
		many();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[0], "lose"))
		return __real_unlink(real(p, argv[1])) ? fop_remove_tree(argv[1]) : 0;
	if (argc >= 2 && !strcmp(argv[0], "bt")) {
		int n = argc > 2 ? atoi(argv[2]) : 0;
		if (!strcmp(argv[1], "hold")) {
			bt.hold = n;
			return 0;
		}
		memset(&bt, 0, sizeof(bt));
		bt.on = strcmp(argv[1], "off");
		*(strcmp(argv[1], "away") ? &bt.decline : &bt.away) = n;
		return 0;
	}
	if (argc == 4 && !strcmp(argv[0], "jar"))
		return jar(argv[1], argv[2], argv[3]);
	if (argc == 2 && !strcmp(argv[0], "run")) {
		snprintf(runs, sizeof(runs), "%s", argv[1]);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[0], "package")) {
		put(argv[1], "PK");
		snprintf(package, sizeof(package), "%s", argv[1]);
		library = !strcmp(argv[2], "library");
		return 0;
	}
	if (argc == 2 && !strcmp(argv[0], "sent"))
		return bt.sent < atoi(argv[1]);
	if (argc == 3 && !strcmp(argv[0], "grow")) {
		FILE *f = __real_fopen(real(p, argv[1]), "ab");
		int r = f ? ftruncate(fileno(f), (off_t)atoi(argv[2]) << 10) : -1;
		if (f)
			fclose(f);
		return r;
	}
	if (argc == 3 && !strcmp(argv[0], "put")) {
		put(argv[1], argv[2]);
		return 0;
	}
	if (!strcmp(argv[0], "settled")) {
		if (ui_front()->ov != UI_OV_PROGRESS)
			return 0;
		usleep(20 * 1000); /* "until" asks a thousand times: the copy has time on a busy host */
		return 1;
	}
	if (!strcmp(argv[0], "pause")) {
		mkdir(FW89_FOLDER_SYSTEM, 0755);
		mkdir(FW89_FOLDER_APPS, 0755);
		put(FW89_FOLDER_APPS "/pause", "x");
		return 0;
	}
	if (!strcmp(argv[0], "ended")) {
		usleep(1000);
		return unfinished_any();
	}
	if (argc == 3 && !strcmp(argv[0], "space")) {
		room[argv[1][0] == 'c'] = strcmp(argv[2], "-") ? strtoull(argv[2], NULL, 10) << 10 : 0;
		return 0;
	}
	if (argc == 3 && !strcmp(argv[0], "fail")) {
		int *n = argv[1][0] == 'w'   ? &fail_write
		         : argv[1][0] == 'u' ? &fail_unlink
		         : argv[1][0] == 'l' ? &fail_list
		                             : &fail_rename;
		pthread_mutex_lock(&lock);
		*n = atoi(argv[2]);
		pthread_mutex_unlock(&lock);
		return 0;
	}
	if (argc == 2 && !strcmp(argv[0], "hold")) {
		ui_thread = pthread_self();
		atomic_store(&held, argv[1][0] == '1');
		return 0;
	}
	if (argc == 3 && !strcmp(argv[0], "has"))
		return has(argv[1], argv[2]);
	if (argc == 2 && !strcmp(argv[0], "none"))
		return __real_lstat(real(p, argv[1]), &st) == 0 ? -1 : 0;
	return -1;
}

static void blank(fw89_screen *s) {
	fw89_screen_set_title(s, "Disk");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "main", .build = blank};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_definition fw89_app_disk = {
        .id = "disk", .name = "files.name", .create = create, .console_command = command};
