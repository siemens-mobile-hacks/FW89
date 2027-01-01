/* SPDX-License-Identifier: MIT */
/* The SGOLDs' fast memory (services/audiod/decoder/src/helix.c) with the real MP3 backend: it holds one
 * decoder whole or none, and a gapless queue's next track gets it once the one before is closed. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned int slow_live; /* Helix's blocks in the heap */

static void *slow_malloc(size_t size) {
	void *p = malloc(size);

	slow_live += p != NULL;
	return p;
}

static void slow_free(void *p) {
	slow_live -= p != NULL;
	free(p);
}

#define FW89_SGOLD_FULL
#define malloc slow_malloc
#define free   slow_free
#include "helix.c"
#undef malloc
#undef free

#define BLOCKS 8u /* of one MP3 decoder */
#define FRAMES 60
#define FRAME  417

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static uint8_t mp3[FRAMES * FRAME]; /* silence: 128 kbit/s, 44.1 kHz, stereo */

struct track {
	struct dec_mem_reader reader;
	void *state; /* NULL: closed */
	unsigned int played; /* frames since the last seek, which go at most to the middle */
};

static void track_open(struct track *t) {
	const struct dec_probe probe = {.format = TAGS_FMT_MP3, .audio_end = sizeof(mp3), .size = sizeof(mp3)};

	dec_reader_mem(&t->reader, mp3, sizeof(mp3));
	t->state = calloc(1, dec_helix_mp3.state_size);
	t->played = 0;
	CHECK(t->state && dec_helix_mp3.open(t->state, &t->reader.r, &probe) == DEC_OK);
}

static void track_play(struct track *t) {
	int16_t pcm[2 * 1152];

	CHECK(dec_helix_mp3.decode(t->state, pcm, 1152) == 1152);
	t->played++;
}

static void track_seek(struct track *t, uint32_t ms) {
	CHECK(dec_helix_mp3.seek(t->state, ms) >= 0);
	t->played = 0;
}

static void track_close(struct track *t) {
	dec_helix_mp3.close(t->state);
	free(t->state);
	t->state = NULL;
}

/* Every track is opened while the one before plays, and that one closed first. */
static void test_queue(void) {
	struct track t[2] = {0};

	track_open(&t[0]);
	CHECK(fast_live == BLOCKS && !slow_live);
	for (int i = 1; i < 14; i++) {
		struct track *now = &t[(i - 1) % 2], *next = &t[i % 2];

		track_play(now);
		track_open(next);
		CHECK(fast_live == BLOCKS && slow_live == BLOCKS);
		track_play(now);
		CHECK(fast_live == BLOCKS && slow_live == BLOCKS);
		track_close(now);
		CHECK(!fast_live && slow_live == BLOCKS);
		track_play(next);
		CHECK(fast_live == BLOCKS && !slow_live);
	}
	/* A seek makes a new decoder: where the old one was. */
	track_seek(&t[1], 500);
	CHECK(fast_live == BLOCKS && !slow_live);
	track_open(&t[0]);
	track_seek(&t[0], 500);
	CHECK(fast_live == BLOCKS && slow_live == BLOCKS);
	track_seek(&t[1], 200);
	CHECK(fast_live == BLOCKS && slow_live == BLOCKS);
	track_close(&t[0]);
	track_close(&t[1]);
	CHECK(!fast_live && !slow_live);
}

/* Players open, play, seek and close as they like. */
static void test_any_order(void) {
	struct track t[3] = {0};

	srand(1);
	for (int i = 0; i < 20000; i++) {
		struct track *one = &t[rand() % 3];
		const int what = rand() % 8;

		if (!one->state)
			track_open(one);
		else if (!what)
			track_close(one);
		else if (what == 1)
			track_seek(one, (uint32_t)rand() % 700);
		else if (one->played < FRAMES / 2 - 1)
			track_play(one);
		unsigned int open = 0;
		for (int k = 0; k < 3; k++)
			open += t[k].state != NULL;
		CHECK((!fast_live || fast_live == BLOCKS) && fast_live + slow_live == BLOCKS * open);
	}
	for (int k = 0; k < 3; k++)
		if (t[k].state)
			track_close(&t[k]);
	CHECK(!fast_live && !slow_live);
	track_open(&t[0]);
	CHECK(fast_live == BLOCKS && !slow_live);
	track_close(&t[0]);
}

static void *other_player(void *arg) {
	void *p;

	(void)arg;
	helix_fast_begin();
	p = helix_malloc(100);
	helix_fast_end();
	CHECK(p && !helix_is_fast(p));
	helix_free(p);
	return NULL;
}

/* A ringtone's player allocates while the music's does. */
static void test_two_players(void) {
	pthread_t thread;

	helix_fast_begin();
	void *a = helix_malloc(100);
	pthread_create(&thread, NULL, other_player, NULL);
	pthread_join(thread, NULL);
	void *b = helix_malloc(100);
	helix_fast_end();
	void *c = helix_malloc(100);
	CHECK(helix_is_fast(a) && helix_is_fast(b) && !helix_is_fast(c));
	helix_free(a);
	CHECK(!helix_fast_free());
	helix_free(b);
	helix_free(c);
	CHECK(helix_fast_free() && !slow_live);
}

int main(void) {
	for (int i = 0; i < FRAMES; i++)
		memcpy(mp3 + i * FRAME, (const uint8_t[]){0xFF, 0xFB, 0x90, 0x00}, 4);
	test_queue();
	test_any_order();
	test_two_players();
	if (failures)
		return 1;
	puts("test_helix_pool: all checks passed");
	return 0;
}
