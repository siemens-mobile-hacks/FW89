/* SPDX-License-Identifier: MIT */
/*
 * apps/music/folder.c on the host (U7): the folder queue's reads run on a thread and the UI
 * thread (here the test, through the poll timer) opens one file per poll; a step during the
 * first read follows it, one during another step is dropped; a run of files that can't be opened
 * is passed over, each once at most; and stopping or closing the app while a read is under way
 * plays nothing and frees everything (ASan, LSan).
 *
 *   test_music_folder WORKDIR
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "music.h"

static int failures;
static char work[200];

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

/* --- The SDK, as far as folder.c uses it ------------------------------------------------------ */

struct fw89_timer {
	void (*fn)(void *ctx);
	void *ctx;
	bool on;
};
static struct fw89_timer timer;
static int timers_started;

fw89_timer *fw89_timer_start(
        fw89_app *app, unsigned ms, bool repeat, void (*fn)(void *ctx), void *ctx) {
	(void)app;
	(void)ms;
	CHECK(repeat && !timer.on);
	timer = (struct fw89_timer){fn, ctx, true};
	timers_started++;
	return &timer;
}

void fw89_timer_stop(fw89_timer *t) {
	CHECK(t == &timer && timer.on);
	timer.on = false;
}

uint32_t fw89_ms(void) {
	return 12345;
}

int fw89_collate(const char *a, const char *b) {
	return strcmp(a, b);
}

/* Files whose name starts with "bad" can't be opened. */
int fw89_file_kind(const char *name) {
	const char *ext = strrchr(name, '.');
	if (ext && !strcmp(ext, ".srt")) /* the file tells, so it needs the path */
		return name[0] == '/' && strstr(name, "/tone.") ? FW89_FILE_AUDIO : FW89_FILE_OTHER;
	return ext && (!strcmp(ext, ".mp3") || !strcmp(ext, ".wav")) ? FW89_FILE_AUDIO
	                                                             : FW89_FILE_OTHER;
}

const char *fw89_path_ext(const char *path) {
	const char *ext = strrchr(path, '.');
	return ext ? ext + 1 : "";
}

static char opened[512];
static int opens, open_fails, seeks;
static uint32_t track;

int fw89_audio_open(const char *path, uint32_t start_ms, bool play) {
	(void)start_ms;
	(void)play;
	const char *name = strrchr(path, '/') + 1;
	opens++;
	if (!strncmp(name, "bad", 3)) {
		open_fails++;
		return -EINVAL;
	}
	snprintf(opened, sizeof(opened), "%s", name);
	track++;
	return 0;
}

int fw89_audio_seek(uint32_t ms) {
	CHECK(ms == 0);
	seeks++;
	return 0;
}

int fw89_audio_state(struct fw89_playback *out) {
	memset(out, 0, sizeof(*out));
	out->state = FW89_PLAY_PLAYING;
	out->track = track;
	return 0;
}

static int readies, shown;

void music_folder_ready(struct music *m) {
	(void)m;
	readies++;
}

void music_folder_shown(struct music *m) {
	(void)m;
	shown++;
}

/* --- Holding the read thread, and joining it ---------------------------------------------------
 */

static pthread_mutex_t gate_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_cv = PTHREAD_COND_INITIALIZER;
static bool gate_closed;
static int waiting; /* threads held at the gate */

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path) {
	pthread_mutex_lock(&gate_mu);
	waiting++;
	pthread_cond_broadcast(&gate_cv);
	while (gate_closed)
		pthread_cond_wait(&gate_cv, &gate_mu);
	waiting--;
	pthread_mutex_unlock(&gate_mu);
	return __real_opendir(path);
}

static void hold(void) {
	pthread_mutex_lock(&gate_mu);
	gate_closed = true;
	pthread_mutex_unlock(&gate_mu);
}

/* Waits until a read is held at the gate. */
static void until_held(void) {
	pthread_mutex_lock(&gate_mu);
	while (!waiting)
		pthread_cond_wait(&gate_cv, &gate_mu);
	pthread_mutex_unlock(&gate_mu);
}

static void release(void) {
	pthread_mutex_lock(&gate_mu);
	gate_closed = false;
	pthread_cond_broadcast(&gate_cv);
	pthread_mutex_unlock(&gate_mu);
}

/* folder.c's threads are detached; these are joinable, so the test knows when they are done. */
static pthread_t threads[256];
static int n_threads;

int __real_pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(
        pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
	(void)attr;
	if (n_threads == (int)(sizeof(threads) / sizeof(threads[0])))
		return EAGAIN;
	int r = __real_pthread_create(&threads[n_threads], NULL, fn, arg);
	if (r == 0)
		*t = threads[n_threads++];
	return r;
}

static void join_all(void) {
	for (int i = 0; i < n_threads; i++)
		pthread_join(threads[i], NULL);
	n_threads = 0;
}

/* --- Helpers ------------------------------------------------------------------------------------
 */

static void touch(const char *dir, const char *name) {
	char p[512];
	snprintf(p, sizeof(p), "%s/%s", dir, name);
	FILE *f = fopen(p, "wb");
	CHECK(f);
	if (f)
		fclose(f);
}

static struct music *app(void) {
	struct music *m = calloc(1, sizeof(*m));
	m->app = (fw89_app *)m;
	return m;
}

/* The app's music_destroy, as far as the folder goes: the app's timers are stopped first. */
static void close_app(struct music *m) {
	timer.on = false;
	music_folder_stop(m, true);
	free(m);
}

static void reset(void) {
	opens = open_fails = seeks = readies = shown = timers_started = 0;
	opened[0] = '\0';
}

/* One poll of the timer, as the UI thread does it, once the read under way is done. */
static bool poll_once(void) {
	if (!timer.on)
		return false;
	join_all();
	int before = opens;
	timer.fn(timer.ctx);
	CHECK(opens - before <= 1);
	return true;
}

static void poll_all(void) {
	for (int i = 0; i < 10000 && poll_once(); i++)
		;
	CHECK(!timer.on);
}

static void start_at(struct music *m, const char *dir, const char *name) {
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	CHECK(music_folder_start(m, path));
	poll_all();
	CHECK(m->folder.on && readies == 1);
}

/* --- Tests --------------------------------------------------------------------------------------
 */

static char plain[300], broken[300], allbad[300], tones[300];

static void test_steps(void) {
	struct music *m = app();
	reset();
	start_at(m, plain, "a.mp3");
	CHECK(m->folder.len == 3 && m->folder.pos == 0);

	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	CHECK(opens == 0 && timer.on);
	poll_all();
	CHECK(!strcmp(opened, "b.mp3") && !strcmp(m->folder.name, "b.mp3") && m->folder.pos == 1);
	CHECK(shown == 1 && !strncmp(m->loose_path + strlen(plain), "/b.mp3", 7));

	CHECK(music_folder_step(m, MUSIC_STEP_END) == -EINPROGRESS);
	poll_all();
	CHECK(!strcmp(opened, "c.mp3") && m->folder.pos == 2 && shown == 2);

	/* At the end without Repeat: nothing more, the file stays. */
	CHECK(music_folder_step(m, MUSIC_STEP_END) == -EINPROGRESS);
	poll_all();
	CHECK(!strcmp(m->folder.name, "c.mp3") && opens == 2 && shown == 3);

	/* Repeat all goes round; Previous within 3 s goes back, past them to the start of the file. */
	m->now.repeat = FW89_REPEAT_ALL;
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	poll_all();
	CHECK(!strcmp(opened, "a.mp3") && m->folder.pos == 0);
	m->play.position_ms = 1000;
	CHECK(music_folder_step(m, MUSIC_STEP_PREV) == -EINPROGRESS);
	poll_all();
	CHECK(!strcmp(opened, "c.mp3") && m->folder.pos == 2);
	m->play.position_ms = 5000;
	CHECK(music_folder_step(m, MUSIC_STEP_PREV) == 0 && seeks == 1);
	m->now.repeat = FW89_REPEAT_ONE;
	int before = opens;
	CHECK(music_folder_step(m, MUSIC_STEP_END) == 0 && opens == before + 1);
	CHECK(!strcmp(opened, "c.mp3"));
	close_app(m);
}

/* A phone's tone plays in its turn; subtitles have the same extension. */
static void test_tones(void) {
	struct music *m = app();
	reset();
	start_at(m, tones, "a.mp3");
	CHECK(m->folder.len == 2);
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	poll_all();
	CHECK(!strcmp(opened, "tone.srt") && m->folder.pos == 1);
	close_app(m);
}

/* Fifty files that can't be opened, then one that can: one open per poll, none on the way. */
static void test_broken_run(void) {
	struct music *m = app();
	reset();
	start_at(m, broken, "a-good.mp3");
	CHECK(m->folder.len == 52);
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	poll_all();
	CHECK(open_fails == 50 && !strcmp(opened, "c-good.mp3") && m->folder.pos == 51);
	CHECK(shown == 1);

	/* Previous from there: past the fifty to the first. */
	reset();
	CHECK(music_folder_step(m, MUSIC_STEP_PREV) == -EINPROGRESS);
	poll_all();
	CHECK(open_fails == 50 && !strcmp(opened, "a-good.mp3") && m->folder.pos == 0);
	/* Before the first, without Repeat: the start of the file. */
	reset();
	CHECK(music_folder_step(m, MUSIC_STEP_PREV) == -EINPROGRESS);
	poll_all();
	CHECK(opens == 0 && seeks == 1 && shown == 1);
	close_app(m);

	/* The file playing went, the rest can't be opened, Repeat all: each tried once, then it
	   stops where it was. */
	m = app();
	reset();
	start_at(m, allbad, "a-good.mp3");
	char gone[512];
	snprintf(gone, sizeof(gone), "%s/a-good.mp3", allbad);
	CHECK(unlink(gone) == 0);
	m->now.repeat = FW89_REPEAT_ALL;
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	poll_all();
	CHECK(open_fails == 6 && opens == 6 && shown == 1);
	close_app(m);
}

/* A step asked for during the first read follows it; one during another step's is dropped. */
static void test_while_reading(void) {
	struct music *m = app();
	char path[512];
	reset();
	snprintf(path, sizeof(path), "%s/a.mp3", plain);
	hold();
	CHECK(music_folder_start(m, path));
	until_held();
	CHECK(music_folder_pending(m) && !m->folder.on);
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	CHECK(music_folder_step(m, MUSIC_STEP_END) == -EINPROGRESS);
	/* The UI polls meanwhile and goes on. */
	timer.fn(timer.ctx);
	CHECK(opens == 0 && readies == 0);
	release();
	poll_all();
	CHECK(readies == 1 && !strcmp(opened, "b.mp3") && opens == 1 && shown == 1);

	hold();
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	until_held();
	CHECK(music_folder_step(m, MUSIC_STEP_END) == -EBUSY);
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EBUSY);
	release();
	poll_all();
	CHECK(!strcmp(opened, "c.mp3") && opens == 2 && shown == 2);
	close_app(m);
}

/* Stopped (another file opened, the library took over) or closed while a read is under way: the
   thread finishes on its own copy and frees it, and nothing plays. */
static void test_cancel(void) {
	struct music *m = app();
	char path[512];
	reset();
	start_at(m, plain, "a.mp3");

	hold();
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	until_held();
	music_folder_stop(m, false);
	CHECK(!timer.on && !music_folder_pending(m));
	release();
	join_all();
	CHECK(opens == 0 && shown == 0);

	/* A new file's read replaces the one under way. */
	m->folder.on = true;
	hold();
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	until_held();
	snprintf(path, sizeof(path), "%s/c.mp3", plain);
	CHECK(music_folder_start(m, path));
	release();
	poll_all();
	CHECK(opens == 0 && m->folder.on && m->folder.pos == 2 && readies == 2);

	/* Closed mid-step, then mid-retry, then during the first read: the app is gone first. */
	hold();
	CHECK(music_folder_step(m, MUSIC_STEP_PREV) == -EINPROGRESS);
	until_held();
	close_app(m);
	release();
	join_all();
	CHECK(opens == 0 && shown == 0);

	m = app();
	reset();
	start_at(m, broken, "a-good.mp3");
	CHECK(music_folder_step(m, MUSIC_STEP_NEXT) == -EINPROGRESS);
	for (int i = 0; i < 10; i++)
		poll_once();
	CHECK(open_fails == 10 && timer.on);
	join_all();
	hold();
	poll_once();
	until_held();
	close_app(m);
	release();
	join_all();
	CHECK(open_fails == 11 && opens == 11);

	m = app();
	snprintf(path, sizeof(path), "%s/a.mp3", plain);
	hold();
	CHECK(music_folder_start(m, path));
	until_held();
	close_app(m);
	release();
	join_all();
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: test_music_folder WORKDIR\n");
		return 2;
	}
	snprintf(work, sizeof(work), "%s", argv[1]);
	mkdir(work, 0755);
	snprintf(plain, sizeof(plain), "%s/plain", work);
	snprintf(broken, sizeof(broken), "%s/broken", work);
	mkdir(plain, 0755);
	mkdir(broken, 0755);
	touch(plain, "a.mp3");
	touch(plain, "b.mp3");
	touch(plain, "c.mp3");
	touch(plain, "notes.txt");
	snprintf(tones, sizeof(tones), "%s/tones", work); /* an absolute path */
	mkdir(tones, 0755);
	touch(tones, "a.mp3");
	touch(tones, "film.srt");
	touch(tones, "tone.srt");
	touch(broken, "a-good.mp3");
	for (int i = 0; i < 50; i++) {
		char name[32];
		snprintf(name, sizeof(name), "bad-%02d.wav", i);
		touch(broken, name);
	}
	touch(broken, "c-good.mp3");
	snprintf(allbad, sizeof(allbad), "%s/allbad", work);
	mkdir(allbad, 0755);
	touch(allbad, "a-good.mp3");
	for (int i = 0; i < 5; i++) {
		char name[32];
		snprintf(name, sizeof(name), "bad-%d.wav", i);
		touch(allbad, name);
	}

	test_steps();
	test_tones();
	test_broken_run();
	test_while_reading();
	test_cancel();
	printf("test_music_folder: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
