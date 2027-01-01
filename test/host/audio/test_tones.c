/* SPDX-License-Identifier: MIT */
/* The tone player of the phone's outputs (services/audiod/src/tones.c) on a fake route: what reaches the DSP's
 * generator and the ringer, and that every end closes the route. */
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <audiod/audiod.h>
#include <platform/audio_route.h>
#include <srt/srt.h>

#include "tones.h"

#define W(x) (x) & 0xff, (x) >> 8
/* A tone that the stock refuses to play, then 440 Hz for 60 ms and a pause of 20, twice. */
static const uint8_t table[] = {'S', 'R', 'T', 'F', 0, 0, W(4), W(0x91f7), W(90), /**/
        'S', 'R', 'T', 'F', 0, 0, W(16), W(SRT_MARKER), W(0), W(440), W(60), W(SRT_NOTHING), W(20),
        W(SRT_REPEAT_END), W(2)};
static bool has_table = true;

static struct audio_tone route;
static struct {
	int ret;
	enum audio_output output;
	unsigned int step, opens, closes, notes, rests;
	bool open;
	int16_t note[9];
} dsp;
static int ringer = -ENOTSUP;
static unsigned int rings, muted;

int audio_route_tone_open(enum audio_output output, unsigned int step, struct audio_tone *tone) {
	assert(!dsp.open);
	dsp.output = output;
	dsp.step = step;
	dsp.opens++;
	*tone = route;
	dsp.open = dsp.ret == 0;
	return dsp.ret;
}
int audio_route_tone(const int16_t block[9]) {
	assert(dsp.open);
	if (block[3] || block[6]) {
		memcpy(dsp.note, block, sizeof(dsp.note));
		dsp.notes++;
	} else {
		dsp.rests++;
	}
	return 0;
}
int audio_route_tone_close(void) {
	dsp.closes += dsp.open;
	dsp.open = false;
	return 0;
}
int audio_route_srt_table(const uint8_t **data, size_t *size) {
	*data = table;
	*size = sizeof(table);
	return has_table ? 0 : -ENOENT;
}
int audio_route_srt_level(unsigned int step, uint8_t *gain) {
	*gain = (uint8_t)(0x30 - step);
	return ringer;
}
int audio_route_srt_gain_get(uint8_t *gain) { *gain = 0; return 0; }
int audio_route_srt_mono_get(uint8_t *mono) { *mono = 0; return 0; }
int audio_route_srt_gain_set(uint8_t gain) { muted += gain == 0x39; return 0; }
int audio_route_srt_mono_set(uint8_t mono) { (void)mono; return 0; }
int audio_route_srt_ringer(unsigned int note) { rings += note == 440; return 0; }

static int no_thread;
int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
	return no_thread ? no_thread : __real_pthread_create(t, a, fn, arg);
}

static void wait_end(void) {
	for (unsigned int i = 0; i < 3000 && tones_active(NULL); i++)
		usleep(1000);
	assert(!tones_active(NULL));
}

int main(void) {
	static const uint16_t forever[] = {SRT_MARKER, 0, 425, 30, SRT_NOTHING, 30, SRT_LOOP, 0};
	struct player_tone t = {.number = 2, .target = SRT_TARGET_DSP, .output = AUDIOD_OUT_SPEAKER, .step = 9};
	const uint8_t *data;
	size_t size;

	/* The numbers count the tones that sound. */
	assert(!tones_stock(1, &data, &size) && data == table + 12 && size == 24);
	assert(tones_stock(2, &data, &size) == -ENOENT);

	/* No memory for the tone's thread: no tone, and the next one tries again. */
	no_thread = EAGAIN;
	assert(tones_play(NULL, &t) == -EAGAIN && !tones_active(NULL) && !dsp.opens);
	assert(!tones_play(NULL, NULL));
	no_thread = 0;

	route = (struct audio_tone){.param = {6491, 16384}, .rate = 8000, .volume = 75};
	assert(!tones_play(NULL, &t) && dsp.output == AUDIO_SPEAKER && dsp.step == 9);
	wait_end();
	assert(dsp.notes == 2 && dsp.rests >= 2 && !rings && dsp.note[1] == 6491 && dsp.note[2] == 16384);
	const double w = 2 * acos(-1) * 440 / 8000;
	assert(abs(dsp.note[3] - (int)(32767 * cos(w))) <= 1 && abs(dsp.note[6] - (int)(32767 * .75 * sin(w))) <= 1);
	/* The output thread closes the route. */
	assert(dsp.open && !tones_play(NULL, NULL) && !dsp.open && dsp.closes == 1);

	/* A call's own, by its level, until it is stopped or another comes. */
	t = (struct player_tone){.words = forever, .n = 8, .target = SRT_TARGET_DSP, .output = AUDIOD_OUT_EARPIECE,
	        .step = 3, .call = true, .endless = true};
	assert(!tones_play(NULL, &t) && dsp.output == AUDIO_EARPIECE && dsp.step == audio_call_step(3));
	usleep(200000);
	assert(tones_active(NULL) && dsp.notes >= 4);
	t.output = AUDIOD_OUT_HEADSET;
	assert(!tones_play(NULL, &t) && dsp.output == AUDIO_HEADSET && dsp.closes == 2);
	assert(!tones_play(NULL, NULL) && !tones_active(NULL) && dsp.closes == 3);

	/* No route, no tone of that number, no table. */
	dsp.ret = -EBUSY;
	assert(tones_play(NULL, &t) == -EBUSY && !tones_active(NULL));
	dsp.ret = 0;
	t = (struct player_tone){.number = 3, .target = SRT_TARGET_DSP};
	assert(tones_play(NULL, &t) == -ENOENT);
	has_table = false;
	t.number = 2;
	assert(tones_play(NULL, &t) == -ENOENT && tones_stock(1, &data, &size) == -ENOENT);
	has_table = true;

	/* The ringer, where there is one. */
	const unsigned int opens = dsp.opens;
	t.target = SRT_TARGET_RINGER;
	assert(tones_play(NULL, &t) == -ENOTSUP && !tones_active(NULL));
	t.target = SRT_TARGET_MIXED;
	assert(tones_play(NULL, &t) == -ENOTSUP && dsp.opens == opens);
	ringer = 0;
	t.target = SRT_TARGET_RINGER;
	assert(!tones_play(NULL, &t));
	wait_end();
	assert(rings == 2 && muted && dsp.opens == opens);
	assert(!tones_play(NULL, NULL));
	puts("PASS");
	return 0;
}
