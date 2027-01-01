/* SPDX-License-Identifier: MIT */
/*
 * The files of the Nano J2ME package: packages/nano/port.c with Nano as the package patches it, on
 * sdk/src/fs.c; and its HTTP requests (network.c). Each run is a process of its own, which a power
 * cut ends at one of its operations on files, or whose drive is full from one of its writes on.
 * NanoStoreMIDlet checks and adds records. With a card, the savegames that Nano 0.6.5 kept there
 * come to the phone.
 *
 *   test_nano STORE.jar WAIT.jar DELETE.jar WORK-DIRECTORY
 *   test_nano HTTP.jar WORK-DIRECTORY        # prints what the jar does
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <fw89/tls.h>

#include "port.h"

#define CHECK(x)                                                                                 \
	do {                                                                                         \
		if (!(x)) {                                                                              \
			fprintf(stderr, "%s:%d: %s\n--- output of the last run\n%s", __FILE__, __LINE__, #x, \
			        output);                                                                     \
			exit(1);                                                                             \
		}                                                                                        \
	} while (0)

enum {
	CUT = 3
};

static const char work[] = "apps"; /* short: a game's folder has 63 bytes */
static char output[8192];
static bool card_in;
static struct {
	int operations, writes, cut_at, full_from;
} *io;

/* --- the drive ------------------------------------------------------------------------------- */

static void operation(void) {
	if (io && ++io->operations == io->cut_at)
		_exit(CUT);
}

int __real_rename(const char *from, const char *to);
int __real_unlink(const char *path);
int __real_open(const char *path, int flags, ...);
ssize_t __real_write(int fd, const void *data, size_t size);
size_t __real_fwrite(const void *data, size_t size, size_t n, FILE *f);
int __wrap_rename(const char *from, const char *to);
int __wrap_unlink(const char *path);
int __wrap_open(const char *path, int flags, ...);
ssize_t __wrap_write(int fd, const void *data, size_t size);
size_t __wrap_fwrite(const void *data, size_t size, size_t n, FILE *f);

/* As on the phone: a taken name isn't replaced. */
int __wrap_rename(const char *from, const char *to) {
	struct stat st;
	operation();
	if (!lstat(to, &st)) {
		errno = EEXIST;
		return -1;
	}
	return __real_rename(from, to);
}
int __wrap_unlink(const char *path) {
	operation();
	return __real_unlink(path);
}
int __wrap_open(const char *path, int flags, ...) {
	va_list ap;
	va_start(ap, flags);
	int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
	va_end(ap);
	int fd = __real_open(path, flags, mode);
	if (flags & O_CREAT)
		operation();
	return fd;
}
static bool full(void) {
	return io->full_from && ++io->writes >= io->full_from;
}
ssize_t __wrap_write(int fd, const void *data, size_t size) {
	if (full()) {
		errno = ENOSPC;
		return -1;
	}
	ssize_t n = __real_write(fd, data, size);
	operation();
	return n;
}
size_t __wrap_fwrite(const void *data, size_t size, size_t n, FILE *f) {
	if (full()) {
		errno = ENOSPC;
		return 0;
	}
	size_t done = __real_fwrite(data, size, n, f);
	fflush(f);
	operation();
	return done;
}

/* --- the rest of the package and the SDK -------------------------------------------------------
 */

int fw89_app_path_of(const char *app_id, const char *name, char *buf, size_t len);
int fw89_app_large_path_of(const char *app_id, const char *name, char *buf, size_t len);
const char *sdk_port_apps_dir(void);
const char *sdk_port_card_apps_dir(void);
bool sdk_port_card_is_mounted(void);
const char *sdk_port_apps_dir(void) {
	return work;
}
const char *sdk_port_card_apps_dir(void) {
	return card_in ? "card" : NULL;
}
bool sdk_port_card_is_mounted(void) {
	return card_in;
}
int fw89_app_resolve_path(const char *name, char *buf, size_t len) {
	return fw89_app_path_of("nano", name, buf, len);
}
int fw89_app_resolve_large_path(const char *name, char *buf, size_t len) {
	return fw89_app_large_path_of("nano", name, buf, len);
}
void nano_audio(nj_port *port) {
	(void)port;
}
void nano_audio_tick(struct game *g, nj_u4 now) {
	(void)g;
	(void)now;
}
void nano_audio_end(struct game *g) {
	(void)g;
}
void nano_device(nj_port *port) {
	(void)port;
}
int fw89_tls_create(const char *host, fw89_tls **out) {
	(void)host;
	(void)out;
	return -ENOSYS;
}
void fw89_tls_destroy(fw89_tls *tls) {
	(void)tls;
}
int fw89_tls_handshake(fw89_tls *tls, int socket) {
	(void)tls;
	(void)socket;
	return -ENOSYS;
}
int fw89_tls_read(fw89_tls *tls, void *buffer, size_t capacity) {
	(void)tls;
	(void)buffer;
	(void)capacity;
	return -ENOSYS;
}
int fw89_tls_write(fw89_tls *tls, const void *data, size_t size) {
	(void)tls;
	(void)data;
	(void)size;
	return -ENOSYS;
}

/* --- runs ---------------------------------------------------------------------------------------
 */

/* Asks until the notice is the one: the game can't be saved while it starts. */
static void ask(struct game *g, enum action action, const char *notice) {
	for (int i = 0; i < 2000; i++) {
		pthread_mutex_lock(&g->mutex);
		bool right = !strcmp(g->notice, notice);
		if (right)
			g->notice[0] = 0;
		else if (!g->action)
			g->action = action;
		pthread_mutex_unlock(&g->mutex);
		if (right)
			return;
		usleep(5000);
	}
	printf("never: %s\n", notice);
}

static void *saves(void *arg) {
	struct game *g = arg;
	ask(g, SAVE, "State saved");
	ask(g, SAVE, "State saved");
	ask(g, LOAD, "State loaded");
	pthread_mutex_lock(&g->mutex);
	g->stop = true;
	pthread_mutex_unlock(&g->mutex);
	return NULL;
}

enum user {
	STARTS,
	SAVES,
	RESTORES
};

/* Runs the jar in a process; its output goes to output. Whether the power was cut. */
static bool run(const char *jar, enum user user, int cut_at, int full_from) {
	int out[2];
	memset(io, 0, sizeof(*io));
	fflush(NULL);
	if (pipe(out))
		exit(2);
	pid_t pid = fork();
	if (!pid) {
		dup2(out[1], 1);
		close(out[0]);
		close(out[1]);
		setvbuf(stdout, NULL, _IONBF, 0);
		struct game *g = calloc(1, sizeof(*g));
		pthread_mutex_init(&g->mutex, NULL);
		g->screen_w = g->width = 132;
		g->screen_h = g->height = 176;
		g->pixels = calloc(132 * 176, 2);
		g->frame = calloc(132 * 176, 2);
		g->heap = 512;
		g->speed = 100;
		g->network = true;
		g->restore = g->stop = user == RESTORES;
		strcpy(g->path, jar);
		io->cut_at = cut_at;
		io->full_from = full_from;
		pthread_t thread;
		if (user == SAVES)
			pthread_create(&thread, NULL, saves, g);
		nano_worker(g);
		if (user == SAVES)
			pthread_join(thread, NULL);
		printf("end: %s\n", g->result);
		_exit(0);
	}
	close(out[1]);
	size_t n = 0;
	for (ssize_t r; (r = read(out[0], output + n, sizeof(output) - 1 - n)) > 0;)
		n += (size_t)r;
	output[n] = 0;
	close(out[0]);
	int status;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && (!WEXITSTATUS(status) || WEXITSTATUS(status) == CUT));
	return WEXITSTATUS(status) == CUT;
}

static bool says(const char *line) {
	return strstr(output, line) != NULL;
}
static int records(void) {
	int n = -1;
	const char *p = strstr(output, "Store: had ");
	CHECK(p && sscanf(p, "Store: had %d whole", &n) == 1 && says(" whole"));
	return n;
}
static void shell(const char *format, ...) {
	char command[700];
	va_list ap;
	va_start(ap, format);
	vsnprintf(command, sizeof(command), format, ap);
	va_end(ap);
	if (system(command))
		exit(2);
}
static void keep(void) {
	shell("rm -rf '%s.kept' card.kept; mkdir -p card; cp -a card card.kept && cp -a '%s' '%s.kept'",
	        work, work, work);
}
static void bring_back(void) {
	shell("rm -rf '%s' card && cp -a card.kept card && cp -a '%s.kept' '%s'", work, work, work);
}

static void stores(const char *jar, const char *delete) {
	for (int n = 0; n < 4; n++) {
		CHECK(!run(jar, STARTS, 0, 0));
		CHECK(records() == n && says("Store: added") && says("Store: closed"));
		CHECK(says(n ? "Store: listed 1" : "Store: listed 0"));
	}
	keep();
	int cuts = 0;
	for (int at = 1;; at++, cuts++) {
		bring_back();
		bool cut = run(jar, STARTS, at, 0);
		bool added = says("Store: added");
		if (!cut)
			break;
		CHECK(!run(jar, STARTS, 0, 0));
		int n = records();
		CHECK(n == 5 || (n == 4 && !added));
		CHECK(says("Store: listed 1\n"));
		/* A store whose last save was cut can be deleted for good. */
		bring_back();
		CHECK(run(jar, STARTS, at, 0));
		CHECK(!run(delete, STARTS, 0, 0));
		CHECK(records() == 0);
	}
	CHECK(cuts >= 5);
	int refused = 0;
	for (int from = 1;; from++) {
		bring_back();
		CHECK(!run(jar, STARTS, 0, from));
		CHECK(records() == 4);
		if (says("Store: added"))
			break;
		CHECK(says("Store: refused"));
		refused++;
		CHECK(!run(jar, STARTS, 0, 0));
		CHECK(records() == 4);
	}
	CHECK(refused >= 3);
	printf("record stores: %d cuts, %d full drives\n", cuts, refused);
}

static void states(const char *jar) {
	shell("rm -rf '%s'", work);
	CHECK(!run(jar, SAVES, 0, 0));
	CHECK(!says("never"));
	CHECK(!run(jar, RESTORES, 0, 0));
	CHECK(says("nano: started") && !says("Store: had"));
	keep();
	/* The snapshot is many writes: cut at the operations around its end, which change names. */
	CHECK(!run(jar, SAVES, 0, 0));
	int operations = io->operations, cuts = 0;
	for (int at = operations; at > operations - 12 && at > 0; at--) {
		bring_back();
		cuts += run(jar, SAVES, at, 0);
		CHECK(!run(jar, RESTORES, 0, 0));
		CHECK(says("nano: started") && !says("Store: had"));
	}
	CHECK(cuts >= 4);
	printf("states: %d cuts\n", cuts);
}

static off_t size_of(const char *path) {
	struct stat st;
	return stat(path, &st) ? -1 : st.st_size;
}
static bool restores(const char *jar) {
	CHECK(!run(jar, RESTORES, 0, 0));
	CHECK(says("nano: started") || says("end: Cannot restore state"));
	return says("nano: started");
}

/* The snapshot is on the card while there is one, and an interrupted save is finished on either
 * drive. */
static void state_places(const char *jar) {
	char hash[9], phone[64], card[64], old[64], tmp[72];
	card_in = true;
	shell("rm -rf '%s' card", work);
	CHECK(!run(jar, SAVES, 0, 0));
	const char *root = strstr(output, "apps/nano/");
	CHECK(!says("never") && root && sscanf(root, "apps/nano/%8[0-9a-f]", hash) == 1);
	snprintf(phone, sizeof(phone), "%s/nano/state-%s", work, hash);
	snprintf(card, sizeof(card), "card/nano/state-%s", hash);
	snprintf(old, sizeof(old), "%s/nano/%s/state", work, hash);
	CHECK(size_of(card) > 0 && size_of(phone) < 0 && restores(jar));
	card_in = false;
	CHECK(!restores(jar));
	CHECK(!run(jar, SAVES, 0, 0));
	CHECK(size_of(phone) > 0 && restores(jar));
	card_in = true;

	shell("rm '%s' && mv '%s' '%s.new'", phone, card, card);
	CHECK(restores(jar) && size_of(card) > 0);
	shell("mkdir -p '%s/nano' && mv '%s' '%s.new'", work, card, phone);
	CHECK(restores(jar) && size_of(phone) > 0 && size_of(card) < 0);
	/* As Nano before 0.6.6 left it: beside a snapshot, .new is a part of one. */
	shell("mv '%s' '%s.new'", phone, old);
	CHECK(restores(jar) && size_of(phone) > 0);
	shell("mv '%s' '%s' && echo part > '%s.new'", phone, old, old);
	snprintf(tmp, sizeof(tmp), "%s.new", old);
	CHECK(restores(jar) && size_of(phone) > 0 && size_of(tmp) < 0);

	/* A part doesn't pass for a snapshot, which would hold the phone's place for it. */
	shell("rm -rf '%s' card", work);
	card_in = false;
	snprintf(tmp, sizeof(tmp), "%s.tmp", phone);
	int at = 1;
	do {
		CHECK(run(jar, SAVES, at++, 0));
	} while (size_of(tmp) <= 0);
	card_in = true;
	CHECK(!restores(jar) && size_of(tmp) < 0);
	CHECK(!run(jar, SAVES, 0, 0));
	CHECK(size_of(card) > 0 && size_of(phone) < 0);
	card_in = false;
}

static bool holds(const char *path, const char *text) {
	char got[32] = "";
	FILE *f = fopen(path, "r");
	bool there = f && fgets(got, sizeof(got), f);
	if (f)
		fclose(f);
	return there && !strcmp(got, text);
}

/* The game's folder of Nano 0.6.5 on the card: its store with 4 records, cheats, a snapshot and a
   part of one, and a file of its own. The phone has a store with 1, last written at the time PHONE,
   or none at all. */
static void old_card(const char *jar, const char *phone, char hash[9]) {
	card_in = false;
	shell("rm -rf '%s' card && mkdir -p card/nano", work);
	for (int n = 0; n < 4; n++)
		CHECK(!run(jar, STARTS, 0, 0));
	const char *root = strstr(output, "apps/nano/");
	CHECK(root && sscanf(root, "apps/nano/%8[0-9a-f]", hash) == 1);
	shell("mv '%s/nano/%s' card/nano/ && mkdir card/nano/%s/files && echo -n song > "
	      "card/nano/%s/files/song"
	      " && cd card/nano/%s && head -c 9000 /dev/zero > cheats.txt && echo part > state.new"
	      " && head -c 8000 /dev/zero > state && touch -d 2020-01-02 *",
	        work, hash, hash, hash, hash);
	if (phone) {
		CHECK(!run(jar, STARTS, 0, 0));
		CHECK(records() == 0);
		shell("touch -d %s '%s/nano/%s/'*", phone, work, hash);
	}
	keep();
	card_in = true;
}

static void from_card(const char *jar) {
	char hash[9], cheats[64], state[64], copy[64], song[64], aside[64];
	struct stat st;
	old_card(jar, NULL, hash);
	snprintf(cheats, sizeof(cheats), "%s/nano/%s/cheats.txt", work, hash);
	snprintf(state, sizeof(state), "card/nano/state-%s", hash);
	snprintf(copy, sizeof(copy), "%s/nano/%s/state", work, hash);
	snprintf(song, sizeof(song), "card/nano/files-%s/song", hash);
	snprintf(aside, sizeof(aside), "card/nano/%s", hash);
	int cuts = 0;
	for (int at = 1;; at++, cuts++) {
		bring_back();
		if (!run(jar, STARTS, at, 0))
			break;
		bool added = says("Store: added");
		CHECK(!run(jar, STARTS, 0, 0));
		int n = records();
		CHECK(n == 5 || (n == 4 && !added));
		CHECK(size_of(cheats) == 9000 && size_of(state) == 8000 && holds(song, "song"));
	}
	CHECK(cuts >= 10 && records() == 4);
	CHECK(size_of(cheats) == 9000 && size_of(state) == 8000 && holds(song, "song"));
	CHECK(stat(aside, &st)); /* nothing is left there */

	/* Without room the game doesn't begin anew, and the card keeps what isn't in the phone. */
	int refused = 0;
	for (int from = 1;; from++) {
		bring_back();
		CHECK(!run(jar, STARTS, 0, from));
		if (!says("end: No room for the saved games. Free some space in the phone."))
			break;
		CHECK(!says("nano: started"));
		refused++;
		CHECK(!run(jar, STARTS, 0, 0));
		CHECK(records() == 4 && size_of(cheats) == 9000);
	}
	CHECK(refused >= 3);

	/* A snapshot never comes to the phone, and a full one doesn't keep the game from starting for
	 * it. */
	bring_back();
	shell("rm card/nano/%s/*.*", hash);
	CHECK(!run(jar, STARTS, 0, 1));
	CHECK(says("nano: started") && size_of(state) == 8000);
	bring_back();
	shell("echo newer > '%s'", state);
	CHECK(!run(jar, STARTS, 0, 0));
	CHECK(records() == 4 && holds(state, "newer\n") && size_of(copy) < 0);

	/* The newer of two stores stays, and an older one on the card isn't deleted. */
	old_card(jar, "2020-01-01", hash);
	CHECK(!run(jar, STARTS, 0, 0));
	CHECK(records() == 4);
	old_card(jar, "2020-01-03", hash);
	for (int i = 1; i < 3; i++) {
		CHECK(!run(jar, STARTS, 0, 0));
		CHECK(records() == i);
		/* The clock was lost: what the card keeps doesn't come back for that. */
		shell("touch -d 2019-01-01 '%s/nano/%s/'*", work, hash);
	}
	snprintf(aside, sizeof(aside), "card/nano/%s/game_save.rms.old", hash);
	CHECK(!stat(aside, &st));

	/* Begun without the card, the game's own files go on in the phone, and only this game's. */
	old_card(jar, NULL, hash);
	shell("rm -rf '%s' && mkdir '%s' && mv card/nano '%s' && mkdir -p '%s/nano/files-00000000/a'",
	        work, work, work, work);
	CHECK(!run(jar, STARTS, 0, 0));
	snprintf(song, sizeof(song), "%s/nano/files-%s/song", work, hash);
	snprintf(state, sizeof(state), "%s/nano/state-%s", work, hash);
	CHECK(records() == 4 && holds(song, "song") && size_of(state) == 8000);
	shell("rm -r '%s/nano/files-%s'", work, hash);
	CHECK(!run(jar, STARTS, 0, 0));
	snprintf(song, sizeof(song), "card/nano/files-%s", hash);
	CHECK(records() == 5 && !stat(song, &st));
	card_in = false;
	printf("from the card: %d cuts, %d full drives\n", cuts, refused);
}

int main(int argc, char **argv) {
	if (argc != 5 && argc != 3)
		return 2;
	io = mmap(NULL, sizeof(*io), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	const char *dir = argv[argc - 1];
	shell("rm -rf '%s' && mkdir -p '%s'", dir, dir);
	if (chdir(dir))
		return 2;
	if (argc == 3) {
		CHECK(!run(argv[1], STARTS, 0, 0));
		fputs(output, stdout);
		return 0;
	}
	stores(argv[1], argv[3]);
	states(argv[2]);
	state_places(argv[2]);
	from_card(argv[1]);
	puts("PASS Nano's files");
	return 0;
}
