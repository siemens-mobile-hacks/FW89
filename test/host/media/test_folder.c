/* SPDX-License-Identifier: MIT */
/*
 * A folder as the queue (mediad/folder.h) on the host: its order, what is in it with and without
 * the library, keys pressed while it is read, shuffle and repeat, bad files, a folder that changes
 * or goes away, 2,000 files, a restart, tags and covers, and memory that runs out.
 * Usage: test_folder WORKDIR
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "service.h"

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)
#define IS(got, want)                                                                       \
	do {                                                                                    \
		const char *g_ = (got);                                                             \
		if (strcmp(g_, want)) {                                                             \
			fprintf(stderr, "%s:%d: \"%s\", not \"%s\"\n", __FILE__, __LINE__, g_, (want)); \
			failures++;                                                                     \
		}                                                                                   \
	} while (0)

static char work[200];

static const char *wpath(const char *fmt, ...) {
	static char buf[4][MDX_PATH_MAX];
	static int k;
	char rel[300];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(rel, sizeof(rel), fmt, ap);
	va_end(ap);
	k = (k + 1) % 4;
	snprintf(buf[k], sizeof(buf[k]), "%s/%s", work, rel);
	return buf[k];
}

/* --- Out of memory -------------------------------------------------------------------------- */

static long fail_at = -1, allocs;
void *__real_md_alloc(size_t n);
void *__real_md_realloc(void *p, size_t n);
void *__wrap_md_alloc(size_t n);
void *__wrap_md_realloc(void *p, size_t n);
void *__wrap_md_alloc(size_t n) {
	return allocs++ == fail_at ? NULL : __real_md_alloc(n);
}
void *__wrap_md_realloc(void *p, size_t n) {
	return allocs++ == fail_at ? NULL : __real_md_realloc(p, n);
}

/* --- Files ---------------------------------------------------------------------------------- */

static void file(const char *name, const void *data, size_t n) {
	FILE *f = fopen(wpath("%s", name), "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	CHECK(fwrite(data, 1, n, f) == n);
	fclose(f);
}

static void files(const char *dir, const char *const *names) {
	char p[300];
	mkdir(wpath("%s", dir), 0755);
	for (; *names; names++) {
		snprintf(p, sizeof(p), "%s/%s", dir, *names);
		file(p, "x", 1);
	}
}

/* A 2 x 2 PNG. */
static const uint8_t cover_png[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xFD, 0xD4, 0x9A,
        0x73, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x44, 0x0C, 0x60, 0xF2, 0x3F, 0x00, 0x1B, 0xF2, 0x03, 0xFD, 0x8E, 0x08, 0xD4, 0xAF, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};

/* An MP3's tag alone: a title, and cover_png with picture. */
static void song(const char *path, const char *title, bool picture) {
	static const uint8_t apic[] = {0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0};
	uint8_t b[400] = {'I', 'D', '3', 3};
	size_t n = 10, t = strlen(title) + 1;
	memcpy(b + n, "TIT2", 4);
	b[n + 7] = (uint8_t)t;
	memcpy(b + n + 11, title, t - 1);
	n += 10 + t;
	if (picture) {
		memcpy(b + n, "APIC", 4);
		b[n + 7] = sizeof(apic) + sizeof(cover_png);
		memcpy(b + n + 10, apic, sizeof(apic));
		memcpy(b + n + 10 + sizeof(apic), cover_png, sizeof(cover_png));
		n += 10 + sizeof(apic) + sizeof(cover_png);
	}
	b[8] = (uint8_t)((n - 10) >> 7);
	b[9] = (uint8_t)((n - 10) & 127);
	file(path, b, n);
}

/* --- The player ----------------------------------------------------------------------------- */

static struct {
	char playing[64], preloaded[64];
	unsigned plays, stops, events;
} pl;

static void base(char *to, const char *path) {
	const char *slash = strrchr(path, '/');
	snprintf(to, 64, "%.63s", slash ? slash + 1 : path);
}

static void p_play(void *ctx, uint32_t track, const char *path, uint32_t start_ms) {
	(void)ctx, (void)track, (void)start_ms;
	base(pl.playing, path);
	pl.plays++;
}
static void p_preload(void *ctx, uint32_t track, const char *path) {
	(void)ctx, (void)track;
	base(pl.preloaded, path);
}
static void p_stop(void *ctx) {
	(void)ctx;
	pl.playing[0] = '\0';
	pl.stops++;
}
static void e_now(void *ctx, const struct mediad_now *now) {
	(void)ctx, (void)now;
	pl.events++;
}

static struct mediad *start_with(const char *root, uint32_t queue_max) {
	static const struct mediad_player_ops ops = {p_play, p_preload, p_stop};
	static const struct mediad_events ev = {NULL, e_now};
	struct mediad_config cfg;
	mediad_config_default(&cfg);
	memset(&pl, 0, sizeof(pl));
	cfg.roots[0] = root ? wpath("%s", root) : NULL;
	cfg.cache_dir = wpath("cache");
	cfg.playlist_dir = wpath("lists");
	cfg.seed = 1234;
	cfg.queue_max = queue_max;
	cfg.player = &ops;
	cfg.events = &ev;
	return mediad_create(&cfg);
}

static struct mediad *fresh(void) {
	char cmd[500];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s/cache'", work);
	CHECK(system(cmd) == 0);
	return start_with(NULL, 5000);
}

/* All the work that is due, and with covers also what comes later. */
static void run(struct mediad *md, bool later) {
	int in;
	while ((in = mediad_step_wait(md)) >= 0) {
		if (in && !later)
			return;
		usleep((useconds_t)in * 1000);
		mediad_step(md);
	}
}

static uint32_t at(struct mediad *md, uint32_t pos) {
	uint32_t id = MDX_NONE;
	mediad_view_page(md, MEDIAD_V_QUEUE, MDX_NONE, pos, 1, &id);
	return id;
}

static const char *queue(struct mediad *md) {
	static char out[1000];
	char path[MDX_PATH_MAX], name[64];
	size_t n = 0;
	out[0] = '\0';
	for (uint32_t i = 0; i < md->qlen; i++) {
		uint32_t id = at(md, i);
		if ((mediad_is_file(id) ? mediad_file_path(id, path, sizeof(path))
		                        : mdx_track_path(&md->idx, id, path, sizeof(path))) < 0)
			strcpy(path, "?");
		base(name, path);
		n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%s", i ? " " : "", name);
	}
	return out;
}

static struct mediad_now now(struct mediad *md) {
	struct mediad_now n;
	mediad_now(md, &n);
	return n;
}

/* --- Tests ---------------------------------------------------------------------------------- */

static const char *const mixed[] = {"10 ten.wav", "2 two.mid", "1 one.MP3", "3 three.amr", "talk.srt",
        "b.flac", "notes.txt", "Clip.mp4", "cover.jpg", ".hidden.mp3", "a.kar", NULL};
#define MIXED "1 one.MP3 2 two.mid 3 three.amr 10 ten.wav a.kar b.flac tone.srt"

static void make_mixed(void) {
	files("mix", mixed);
	file("mix/tone.srt", "SRTF\0\0\0\0\0\0\0\0", 12);
	mkdir(wpath("mix/sub"), 0755);
	mkdir(wpath("mix/album.mp3"), 0755);
	file("mix/sub/in.mp3", "x", 1);
}

static void test_order(void) {
	struct mediad *md = fresh();
	make_mixed();
	CHECK(mediad_play_file(md, wpath("mix/2 two.mid")) == MEDIAD_EOK);
	/* It plays before anything else is known. */
	IS(pl.playing, "2 two.mid");
	IS(queue(md), "2 two.mid");
	CHECK(now(md).pos == MDX_NONE && now(md).state == MEDIAD_PLAYING);
	unsigned events = pl.events;
	run(md, false);
	IS(queue(md), MIXED);
	CHECK(now(md).pos == 1 && now(md).len == 7 && pl.plays == 1);
	CHECK(pl.events - events <= 2); /* the folder, the song's tags */
	IS(pl.preloaded, "3 three.amr");
	for (unsigned i = 0; i < 5; i++)
		mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	CHECK(now(md).pos == 6 && now(md).state == MEDIAD_PLAYING);
	IS(pl.preloaded, "");
	CHECK(mediad_next(md) == MEDIAD_ERANGE);
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	CHECK(now(md).pos == 6 && now(md).state == MEDIAD_STOPPED);

	/* Previous restarts the song after 3 s. */
	mediad_player_event(md, MEDIAD_PE_PLAYING, 5000);
	CHECK(mediad_prev(md) == MEDIAD_EOK && now(md).pos == 6);
	CHECK(mediad_prev(md) == MEDIAD_EOK && now(md).pos == 5);
	IS(pl.playing, "b.flac");

	/* Not a sound; the queue stays. */
	CHECK(mediad_play_file(md, wpath("mix/talk.srt")) == MEDIAD_EINVAL);
	CHECK(mediad_play_file(md, wpath("mix/notes.txt")) == MEDIAD_EINVAL);
	CHECK(mediad_play_file(md, "relative.mp3") == MEDIAD_EINVAL);
	CHECK(mediad_play_file(md, wpath("mix/")) == MEDIAD_EINVAL);
	IS(queue(md), MIXED);
	mediad_destroy(md);
}

/* The library decides neither what plays nor when, and its queue and the folder replace each
 * other. */
static void test_library(void) {
	struct mediad *md = fresh();
	uint32_t id;
	mediad_destroy(md);
	md = start_with("mix", 5000);
	CHECK(mediad_play_file(md, wpath("mix/1 one.MP3")) == MEDIAD_EOK);
	CHECK(mediad_scan_start(md) == MEDIAD_EOK);
	mediad_scan_step(md, 4);
	run(md, false);
	IS(queue(md), MIXED);
	uint32_t before = at(md, 3);
	while (mediad_scan_step(md, 8) > 0)
		;
	CHECK(mediad_view_count(md, MDX_V_SONGS, MDX_NONE) == 5);
	IS(queue(md), MIXED);
	CHECK(at(md, 3) == before && now(md).pos == 0 && now(md).state == MEDIAD_PLAYING);

	/* A library song after the current file, and the state of both kinds. */
	CHECK(mdx_find_path(&md->idx, wpath("mix/sub/in.mp3"), &id) == MDX_OK);
	CHECK(mediad_queue_add(md, id, true) == MEDIAD_EOK);
	CHECK(mediad_next(md) == MEDIAD_EOK);
	IS(pl.playing, "in.mp3");
	mediad_destroy(md);
	md = start_with("mix", 5000);
	IS(queue(md), "1 one.MP3 in.mp3 2 two.mid 3 three.amr 10 ten.wav a.kar b.flac tone.srt");
	CHECK(now(md).pos == 1 && mediad_step_wait(md) == 0);
	CHECK(mediad_scan_start(md) == MEDIAD_EOK);
	while (mediad_scan_step(md, 8) > 0)
		;
	CHECK(now(md).len == 8 && now(md).pos == 1);

	uint32_t old = at(md, 0);
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 0) == MEDIAD_EOK);
	char path[MDX_PATH_MAX];
	struct mediad_song s;
	CHECK(mediad_file_path(old, path, sizeof(path)) < 0 && !mediad_file_song(old, &s));
	CHECK(mediad_queue_add(md, old, false) == MEDIAD_ERANGE);
	CHECK(now(md).len == 5 && !mediad_is_file(now(md).track));
	CHECK(mediad_play_file(md, wpath("mix/a.kar")) == MEDIAD_EOK);
	run(md, false);
	IS(queue(md), MIXED);
	mediad_destroy(md);
}

/* Keys and ends while the folder is being read count from the opened file. */
static void test_early_keys(void) {
	static const struct {
		const char *open;
		int steps;
		bool ended, failed;
		uint8_t repeat;
		const char *plays;
		uint32_t pos;
	} t[] = {
	        {"2 two.mid", 1, false, false, MEDIAD_REPEAT_OFF, "3 three.amr", 2},
	        {"2 two.mid", 3, false, false, MEDIAD_REPEAT_OFF, "a.kar", 4},
	        {"2 two.mid", -1, false, false, MEDIAD_REPEAT_OFF, "1 one.MP3", 0},
	        {"2 two.mid", -5, false, false, MEDIAD_REPEAT_OFF, "1 one.MP3", 0},
	        {"2 two.mid", -2, false, false, MEDIAD_REPEAT_ALL, "tone.srt", 6},
	        {"tone.srt", 1, false, false, MEDIAD_REPEAT_ALL, "1 one.MP3", 0},
	        {"tone.srt", 1, false, false, MEDIAD_REPEAT_OFF, "tone.srt", 6},
	        {"2 two.mid", 0, true, false, MEDIAD_REPEAT_OFF, "3 three.amr", 2},
	        {"tone.srt", 0, true, false, MEDIAD_REPEAT_OFF, NULL, 6},
	        {"tone.srt", 0, true, false, MEDIAD_REPEAT_ALL, "1 one.MP3", 0},
	        {"2 two.mid", 0, false, true, MEDIAD_REPEAT_ONE, "3 three.amr", 2},
	        {"tone.srt", 0, false, true, MEDIAD_REPEAT_OFF, NULL, 6},
	        {"missing.mp3", 0, false, true, MEDIAD_REPEAT_OFF, NULL, 6},
	};
	struct mediad *md = fresh();
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		int was = failures;
		mediad_set_repeat(md, t[i].repeat);
		CHECK(mediad_play_file(md, wpath("mix/%s", t[i].open)) == MEDIAD_EOK);
		for (int k = 0; k < t[i].steps; k++)
			CHECK(mediad_next(md) == MEDIAD_EOK);
		for (int k = 0; k > t[i].steps; k--)
			CHECK(mediad_prev(md) == MEDIAD_EOK);
		if (t[i].ended)
			mediad_player_event(md, MEDIAD_PE_ENDED, 0);
		if (t[i].failed)
			mediad_player_event(md, MEDIAD_PE_FAILED, 0);
		run(md, false);
		IS(pl.playing, t[i].plays ? t[i].plays : "");
		CHECK(now(md).pos == t[i].pos);
		CHECK(now(md).state == (t[i].plays ? MEDIAD_PLAYING : MEDIAD_STOPPED));
		if (failures != was)
			fprintf(stderr, "in case %zu\n", i);
	}
	/* Repeating one: the opened file goes on by itself. */
	mediad_set_repeat(md, MEDIAD_REPEAT_ONE);
	CHECK(mediad_play_file(md, wpath("mix/a.kar")) == MEDIAD_EOK);
	IS(pl.preloaded, "a.kar");
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	CHECK(now(md).state == MEDIAD_PLAYING);
	/* A stop takes back what was asked. */
	mediad_set_repeat(md, MEDIAD_REPEAT_OFF);
	CHECK(mediad_play_file(md, wpath("mix/a.kar")) == MEDIAD_EOK);
	mediad_next(md);
	mediad_player_event(md, MEDIAD_PE_STOPPED, 700);
	run(md, false);
	CHECK(now(md).state == MEDIAD_STOPPED && now(md).pos == 4 && now(md).position_ms == 700);
	/* Changes of the queue wait for the folder. */
	CHECK(mediad_play_file(md, wpath("mix/a.kar")) == MEDIAD_EOK);
	CHECK(mediad_queue_remove(md, 0) == MEDIAD_EOK);
	IS(queue(md), "1 one.MP3 2 two.mid 3 three.amr 10 ten.wav b.flac tone.srt");
	IS(pl.playing, "b.flac");
	CHECK(mediad_play_file(md, wpath("mix/a.kar")) == MEDIAD_EOK);
	CHECK(mediad_queue_clear(md) == MEDIAD_EOK && mediad_step_wait(md) == -1);
	CHECK(now(md).track == MDX_NONE && now(md).state == MEDIAD_STOPPED);
	mediad_destroy(md);
}

static void test_shuffle(void) {
	struct mediad *md = fresh();
	mediad_set_shuffle(md, true);
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	CHECK(mediad_play_file(md, wpath("mix/3 three.amr")) == MEDIAD_EOK);
	run(md, false);
	CHECK(now(md).pos == 0 && now(md).len == 7);
	CHECK(strcmp(queue(md), MIXED) && !strncmp(queue(md), "3 three.amr ", 12));
	/* Every file once in a round. */
	unsigned seen = 0;
	for (unsigned i = 0; i < 7; i++) {
		seen |= 1u << (now(md).track & 0xFFFF);
		mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	}
	CHECK(__builtin_popcount(seen) == 7 && now(md).pos == 0);
	mediad_set_shuffle(md, false);
	IS(queue(md), MIXED);
	CHECK(now(md).pos == 2);
	mediad_destroy(md);
}

static void test_bad_files(void) {
	struct mediad *md = fresh();
	files("gone", mixed);
	CHECK(mediad_play_file(md, wpath("gone/1 one.MP3")) == MEDIAD_EOK);
	run(md, false);
	/* The next two are damaged. */
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	IS(pl.playing, "10 ten.wav");
	mediad_player_event(md, MEDIAD_PE_PLAYING, 10);
	/* Without its folder it stops instead of trying the others. */
	char cmd[500];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s/gone'", work);
	CHECK(system(cmd) == 0);
	unsigned plays = pl.plays;
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	CHECK(now(md).state == MEDIAD_STOPPED && now(md).pos == 3 && pl.plays == plays);

	/* All of them: one lap. */
	mediad_set_repeat(md, MEDIAD_REPEAT_ALL);
	CHECK(mediad_play_file(md, wpath("mix/1 one.MP3")) == MEDIAD_EOK);
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	run(md, false);
	for (plays = 0; now(md).state == MEDIAD_PLAYING && plays < 20; plays++)
		mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	CHECK(plays == 6);
	mediad_destroy(md);
}

/* A drive that is out while its folder is read, and one that is there again later. */
static void test_drive(void) {
	struct mediad *md = fresh();
	static char root[MDX_PATH_MAX];
	strcpy(root, wpath("mix"));
	CHECK(mediad_play_file(md, wpath("mix/2 two.mid")) == MEDIAD_EOK);
	mediad_step(md); /* the tags */
	mediad_drive_out(md, root);
	CHECK(mediad_step_wait(md) == -1);
	mediad_drive_out(md, NULL);
	run(md, false);
	IS(queue(md), MIXED);

	CHECK(mediad_play_file(md, wpath("mix/2 two.mid")) == MEDIAD_EOK);
	CHECK(rename(wpath("mix"), wpath("pulled")) == 0);
	run(md, false);
	CHECK(now(md).len == 1 && now(md).pos == MDX_NONE && now(md).state == MEDIAD_PLAYING);
	mediad_player_event(md, MEDIAD_PE_FAILED, 0);
	CHECK(now(md).state == MEDIAD_STOPPED);
	mediad_destroy(md);
	md = start_with(NULL, 5000);
	CHECK(now(md).len == 1);
	run(md, false);
	CHECK(rename(wpath("pulled"), wpath("mix")) == 0);
	mediad_drive_out(md, NULL);
	run(md, false);
	IS(queue(md), MIXED);
	CHECK(now(md).pos == 1 && now(md).state == MEDIAD_STOPPED);
	mediad_destroy(md);
}

/* The queue comes back as it was, with files and order, without reading the folder again. */
static void test_restart(void) {
	struct mediad *md = fresh();
	char list[1000];
	mediad_set_shuffle(md, true);
	CHECK(mediad_play_file(md, wpath("mix/tone.srt")) == MEDIAD_EOK);
	run(md, false);
	mediad_next(md);
	mediad_player_event(md, MEDIAD_PE_POSITION, 4321);
	strcpy(list, queue(md));
	mediad_destroy(md);
	file("mix/new.mp3", "x", 1);
	md = start_with(NULL, 5000);
	IS(queue(md), list);
	struct mediad_now n = now(md);
	CHECK(n.pos == 1 && n.position_ms == 4321 && n.shuffle && n.state == MEDIAD_STOPPED);
	CHECK(mediad_resume(md) == MEDIAD_EOK);
	/* As a playlist beside the files, without the marks. */
	mkdir(wpath("lists"), 0755);
	CHECK(mediad_queue_save(md, "mine") == MEDIAD_EOK);
	char text[4000] = "";
	FILE *f = fopen(wpath("lists/mine.m3u8"), "r");
	CHECK(f && fread(text, 1, sizeof(text) - 1, f) > 0);
	if (f)
		fclose(f);
	CHECK(!strstr(text, "#FW89") && strstr(text, "/mix/tone.srt\n"));
	unlink(wpath("mix/new.mp3"));
	mediad_destroy(md);
}

static double ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6;
}

static void test_big(void) {
	struct mediad *md = fresh();
	size_t empty, full, peak;
	mkdir(wpath("big"), 0755);
	for (unsigned i = 0; i < 2000; i++) {
		char name[100];
		snprintf(name, sizeof(name), "big/%u Some artist - A song's name.mp3", i * 7 % 2000 + 1);
		file(name, "x", 1);
	}
	mediad_mem_stats(&empty, &peak);
	mediad_mem_reset_peak();
	CHECK(mediad_play_file(md, wpath("big/1500 Some artist - A song's name.mp3")) == MEDIAD_EOK);
	double longest = 0;
	unsigned steps = 0;
	while (md_folder_reading(md)) {
		double t0 = ms();
		mediad_step(md);
		double t = ms() - t0;
		longest = t > longest ? t : longest;
		steps++;
	}
	mediad_mem_stats(&full, &peak);
	printf("a folder of 2000 files: %zu bytes, %zu while it is read, %u steps, the longest %.1f ms\n",
	        full - empty, peak - empty, steps, longest);
	CHECK(now(md).pos == 1499 && now(md).len == 2000);
	IS(pl.preloaded, "1501 Some artist - A song's name.mp3");
	mediad_destroy(md);

	/* More than the queue takes: those around the opened one. */
	static const unsigned opened[][2] = {{1, 0}, {40, 39}, {1000, 50}, {1999, 98}, {2000, 99}};
	for (unsigned i = 0; i < 5; i++) {
		md = start_with(NULL, 100);
		CHECK(mediad_play_file(md, wpath("big/%u Some artist - A song's name.mp3", opened[i][0])) ==
		        MEDIAD_EOK);
		run(md, false);
		CHECK(now(md).len == 100);
		char path[MDX_PATH_MAX], first[64];
		uint32_t pos = now(md).pos;
		CHECK(pos + 1 >= opened[i][1] && pos <= opened[i][1] + 1);
		CHECK(mediad_file_path(at(md, 0), path, sizeof(path)) > 0);
		base(first, path);
		CHECK((unsigned)atoi(first) == opened[i][0] - pos);
		CHECK(mediad_file_path(at(md, 99), path, sizeof(path)) > 0);
		base(first, path);
		CHECK((unsigned)atoi(first) == opened[i][0] - pos + 99);
		mediad_queue_clear(md);
		mediad_destroy(md);
	}
}

/* Titles and covers: the current and the next file's are read, the others have their names. */
static void test_songs(void) {
	struct mediad_song s;
	struct mediad_place place;
	struct mediad *md = fresh();
	mkdir(wpath("tags"), 0755);
	song("tags/1.mp3", "First", true);
	song("tags/2.mp3", "Second", true);
	song("tags/3 third.mp3", "", false);
	file("tags/Folder.png", cover_png, sizeof(cover_png));
	static uint16_t px[128 * 128];

	CHECK(mediad_play_file(md, wpath("tags/1.mp3")) == MEDIAD_EOK);
	CHECK(mediad_file_song(now(md).track, &s));
	IS(s.title, "1");
	CHECK(!mediad_song_now(&s, &place));
	run(md, false);
	CHECK(mediad_file_song(at(md, 0), &s) && !s.cover);
	IS(s.title, "First");
	CHECK(s.id == at(md, 0) && s.tag_types == TAGS_HAS_ID3V23);
	unsigned events = pl.events;
	run(md, true);
	CHECK(pl.events == events + 1); /* the cover */
	CHECK(mediad_song_now(&s, &place) && place.pos == 0 && place.len == 3);
	uint32_t cover = s.cover;
	CHECK(cover && (s.flags & MDX_TF_COVER_EMBEDDED));
	for (unsigned i = 0; i < MDT_SIZES; i++)
		CHECK(mediad_file_cover(cover, i, px, sizeof(px) / 2) == md->tc.sizes[i]);
	CHECK(mediad_file_cover(cover, MDT_PLAYER, px, 10) == 0);
	CHECK(mediad_file_cover(cover + 1, MDT_THUMB, px, sizeof(px) / 2) == 0);

	/* The next one's are there at the change. */
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	CHECK(mediad_song_now(&s, &place) && place.pos == 1 && s.cover == cover);
	IS(s.title, "Second");
	run(md, true);
	mediad_player_event(md, MEDIAD_PE_ENDED, 0);
	CHECK(mediad_song_now(&s, &place) && (s.flags & MDX_TF_TITLE_FROM_NAME));
	IS(s.title, "3 third");
	CHECK(s.cover == cover && (s.flags & MDX_TF_COVER_FOLDER));
	mediad_destroy(md);

	/* The library's entry goes first, and its cover is in the pack. */
	md = start_with("tags", 5000);
	CHECK(mediad_scan_start(md) == MEDIAD_EOK);
	while (mediad_scan_step(md, 8) > 0)
		;
	CHECK(mediad_play_file(md, wpath("tags/2.mp3")) == MEDIAD_EOK);
	run(md, true);
	CHECK(mediad_song_now(&s, &place) && s.cover == cover && !md->folder.pixels);
	IS(s.title, "Second");
	/* A library queue has the same. */
	CHECK(mediad_queue_set(md, MDX_V_SONGS, MDX_NONE, 1) == MEDIAD_EOK);
	CHECK(!mediad_song_now(&s, &place));
	run(md, true);
	CHECK(mediad_song_now(&s, &place) && place.pos == 1 && place.len == 3);
	IS(s.title, "First");
	mediad_destroy(md);
}

static void test_memory(void) {
	struct mediad *md = fresh();
	for (long i = 0; i < 40; i++) {
		allocs = 0;
		fail_at = i;
		int r = mediad_play_file(md, wpath("tags/1.mp3"));
		run(md, false);
		fail_at = -1;
		CHECK(r == MEDIAD_EOK ? now(md).state == MEDIAD_PLAYING && now(md).len >= 1
		                      : r == MEDIAD_ENOMEM);
	}
	CHECK(now(md).len == 3);
	mediad_destroy(md);
}

static int asked(struct mediad *md, const char *path, uint32_t hash, struct mediad_msg *reply) {
	struct mediad_msg req;
	size_t n = strlen(path);
	for (size_t i = 0; i == 0 || i < n; i += MEDIAD_PART_MAX) {
		memset(&req, 0, sizeof(req));
		req.type = MEDIAD_REQ_PATH;
		req.u.part.offset = (uint32_t)i;
		memcpy(req.u.part.text, path + i, n - i < MEDIAD_PART_MAX ? n - i : MEDIAD_PART_MAX);
		mediad_handle(md, &req, reply);
		if (reply->status)
			return reply->status;
	}
	memset(&req, 0, sizeof(req));
	req.type = MEDIAD_REQ_PLAY_FILE;
	req.u.item.id = hash;
	mediad_handle(md, &req, reply);
	return reply->status;
}

static void test_messages(void) {
	struct mediad *md = fresh();
	struct mediad_msg reply;
	char path[MDX_PATH_MAX + 100];
	strcpy(path, wpath("mix/10 ten.wav"));
	CHECK(asked(md, path, mdx_path_hash(path, MDX_HASH_INIT), &reply) == MEDIAD_EOK);
	CHECK(mediad_is_file(reply.u.now.track) && reply.u.now.pos == MDX_NONE &&
	        reply.u.now.state == MEDIAD_PLAYING);
	CHECK(asked(md, path, 1, &reply) == MEDIAD_EBUSY);
	memset(path, 'x', sizeof(path) - 1);
	path[0] = '/';
	path[sizeof(path) - 1] = '\0';
	CHECK(asked(md, path, 1, &reply) == MEDIAD_EINVAL);
	mediad_destroy(md);
}

int main(int argc, char **argv) {
	char cmd[500];
	snprintf(work, sizeof(work), "%s", argc > 1 ? argv[1] : "/tmp/fw89-folder-test");
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	if (system(cmd))
		return 2;
	test_order();
	test_library();
	test_early_keys();
	test_shuffle();
	test_bad_files();
	test_drive();
	test_restart();
	test_big();
	test_songs();
	test_memory();
	test_messages();
	printf(failures ? "%d failed\n" : "ok\n", failures);
	return failures != 0;
}
