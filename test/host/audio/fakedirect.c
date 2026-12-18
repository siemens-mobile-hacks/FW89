/* SPDX-License-Identifier: MIT */
/* Direct output on the host (doc/mp3-dsp.md): fakeout with the DSP's part of it, the granules'
 * synthesis by mp3_synth_run() (which dsp/mp3/synth.asm matches word for word) and the gain
 * arithmetic of the worker's copy, without its ramp. */
#include <errno.h>
#include <string.h>

#include <audiod/mp3_synth.h>

#include "fakeout.h"

static struct mp3_synth synth;
static unsigned int channels;
static uint16_t gain_q14;
static size_t played, hook_at;
static void (*hook)(void *);
static void *hook_arg;
static size_t unready_from, unready_to;

static uint16_t q14(uint16_t gain) {
	return gain >= 32768u ? 0x4000u : (uint16_t)(gain >> 1);
}

static int d_start(void *ctx, unsigned int ch, uint16_t gain) {
	(void)ctx;
	channels = ch;
	gain_q14 = q14(gain);
	return 0;
}

static bool d_ready(void *ctx);

static int d_granule(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie) {
	static int16_t pcm[2 * MP3_SYNTH_SAMPLES], out[2 * MP3_SYNTH_SAMPLES];

	if (!d_ready(ctx))
		return -ENOTSUP;

	if (!*cookie) {
		mp3_synth_reset(&synth); /* the driver's reset flag for a new stream */
		*cookie = 1;
	}
	memset(pcm, 0, sizeof(pcm));
	if (g->job && mp3_synth_run(&synth, g->job, g->words, pcm) < 0)
		return -1;
	for (unsigned int i = 0; i < g->frames; i++)
		for (unsigned int c = 0; c < 2; c++) {
			int32_t x = pcm[(g->head + i) * channels + (channels == 2 ? c : 0)];
			out[2 * i + c] = (int16_t)((x * gain_q14) >> 14);
		}
	int err = g->frames ? fakeout_ops.write(ctx, out, 2u * g->frames) : 0;

	played += g->frames;
	if (hook && played >= hook_at) {
		void (*fn)(void *) = hook;

		hook = NULL;
		fn(hook_arg); /* the player's lock is free during this call */
	}
	return err;
}

static int d_gain(void *ctx, uint16_t gain) {
	(void)ctx;
	gain_q14 = q14(gain);
	return 0;
}

static int d_end(void *ctx) {
	(void)ctx;
	return 0;
}

/* Not ready while the output has between unready_from and unready_to frames. */
static bool d_ready(void *ctx) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	size_t frames = f->n / 2;
	pthread_mutex_unlock(&f->mu);
	return frames < unready_from || frames >= unready_to;
}

void fakedirect_unready(size_t from, size_t to) {
	unready_from = from;
	unready_to = to;
}

void fakedirect_at(size_t frames, void (*fn)(void *), void *arg) {
	hook_at = frames;
	hook = fn;
	hook_arg = arg;
}

void fakedirect_ops(struct player_out_ops *ops) {
	*ops = fakeout_ops;
	ops->direct_start = d_start;
	ops->direct_granule = d_granule;
	ops->direct_gain = d_gain;
	ops->direct_ready = d_ready;
	ops->direct_end = d_end;
}
