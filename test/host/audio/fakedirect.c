/* SPDX-License-Identifier: MIT */
/* Direct output on the host (doc/mp3-dsp.md): fakeout with the DSP's part of it, the granules'
 * synthesis by mp3_synth_run() and aac_synth_run() (which dsp/mp3/synth.asm and dsp/aac/synth.asm
 * match word for word), FLAC frames by flacmodel.c, and the gain arithmetic of the worker's copy,
 * without its ramp. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/aac_synth.h>
#include <audiod/mp3_synth.h>

#include "fakeout.h"
#include "flacmodel.h"

static struct mp3_synth synth;
static struct aac_synth aac;
static struct flacmodel flac;
static int16_t pcm[2 * DEC_FLAC_DSP_MAX_BLOCK], out[2 * DEC_FLAC_DSP_MAX_BLOCK];
static unsigned int channels;
static uint16_t gain_q14;
static size_t played, hook_at;
static void (*hook)(void *);
static void *hook_arg;
static size_t unready_from, unready_to;
static size_t fail_at;
static int fail_err;
static unsigned int aac_limit;
static size_t fifo, fifo_n; /* a headset's: subbands come for this many frames at a time */

static uint16_t q14(uint16_t gain) {
	return gain >= 32768u ? 0x4000u : (uint16_t)(gain >> 1);
}

/* Frames the DSP still takes before fakedirect_fail()'s error. */
static size_t before_fail(struct fakeout *f, size_t frames) {
	pthread_mutex_lock(&f->mu);
	size_t n = f->n / 2;
	if (fail_err && n + frames > fail_at)
		frames = n < fail_at ? fail_at - n : 0;
	pthread_mutex_unlock(&f->mu);
	return frames;
}

static int d_start(void *ctx, unsigned int ch, uint16_t gain) {
	if (!before_fail(ctx, 1))
		return fail_err;
	channels = ch;
	gain_q14 = q14(gain);
	return 0;
}

static bool d_ready(void *ctx);

/* The entry's PCM; an AAC frame's second half is left from its first. */
static int synthesize(const struct dec_direct_granule *g) {
	if (g->again)
		return 0;
	memset(pcm, 0, sizeof(pcm));
	if (!g->job)
		return 0;
	if (g->codec == DEC_DIRECT_RAW_AAC)
		return 0; /* the sink's decoder plays it: silence here */
	if (g->codec == DEC_DIRECT_AAC)
		return aac_synth_run(&aac, g->job, g->words, pcm);
	if (g->codec == DEC_DIRECT_FLAC) {
		const uint16_t *w = g->job;
		const struct dec_flac_frame f = {.data = (const uint8_t *)(w + 4), .len = w[0],
		        .header_len = w[1], .blocksize = w[2], .assignment = w[3] & 15,
		        .channels = (w[3] >> 4) & 15, .bps = w[3] >> 8};
		return flacmodel_frame(&flac, &f, pcm) == f.blocksize ? 0 : -1;
	}
	return mp3_synth_run(&synth, g->job, g->words, pcm);
}

static int d_granule(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie,
        unsigned int *sent) {
	if (!d_ready(ctx) || (g->codec == DEC_DIRECT_RAW_AAC) != (aac_limit != 0) ||
	        (aac_limit && !g->job))
		return -ENOTSUP;
	unsigned int frames = (unsigned int)before_fail(ctx, g->frames);
	int fail = frames < g->frames ? fail_err : 0;

	/* Only a FLAC frame goes out in parts. */
	if (fail && (g->codec != DEC_DIRECT_FLAC || !frames))
		return fail;

	if (!*cookie) {
		mp3_synth_reset(&synth); /* the driver's reset flag for a new stream */
		aac_synth_reset(&aac);
		*cookie = 1;
	}
	if (synthesize(g) < 0)
		return -1;
	for (unsigned int i = 0; i < frames; i++)
		for (unsigned int c = 0; c < 2; c++) {
			int32_t x = pcm[(g->head + i) * channels + (channels == 2 ? c : 0)];
			out[2 * i + c] = (int16_t)((x * gain_q14) >> 14);
		}
	int err = 0;
	if (fifo) {
		static int16_t held[4 * DEC_FLAC_DSP_MAX_BLOCK];
		size_t n = fifo_n + frames, whole = n - n % fifo;

		memcpy(held + 2 * fifo_n, out, 4u * frames);
		err = whole ? fakeout_ops.write(ctx, held, 2u * whole) : 0;
		fifo_n = n - whole;
		memmove(held, held + 2 * whole, 4u * fifo_n);
	} else if (frames) {
		err = fakeout_ops.write(ctx, out, 2u * frames);
	}

	played += frames;
	if (hook && played >= hook_at) {
		void (*fn)(void *) = hook;

		hook = NULL;
		fn(hook_arg); /* the player's lock is free during this call */
	}
	if (fail && !err)
		*sent = frames;
	return err ? err : fail;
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

void fakedirect_fail(size_t frames, int err) {
	fail_at = frames;
	fail_err = err;
}

void fakedirect_passthrough(unsigned int limit) {
	aac_limit = limit;
}

static unsigned int d_aac_limit(void) {
	return aac_limit;
}

void fakedirect_fifo(size_t frames) {
	fifo = frames;
}

static size_t d_left(void *ctx) {
	(void)ctx;
	size_t n = fifo_n;

	fifo_n = 0;
	return n;
}

/* The largest difference between the frames the player says went out last and those that did. */
static int history_error = -1;

static void d_history(void *ctx, const int16_t *before) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	history_error = 0;
	for (size_t i = 0; i < 2 * PLAYER_HISTORY; i++) {
		size_t at = f->n + i;
		int sent = at < 2 * PLAYER_HISTORY ? 0 : f->buf[at - 2 * PLAYER_HISTORY];
		int d = abs(before[i] - sent);

		history_error = d > history_error ? d : history_error;
	}
	pthread_mutex_unlock(&f->mu);
}

int fakedirect_history_error(void) {
	return history_error;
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
	ops->direct_left = d_left;
	ops->history = d_history;
	ops->direct_flac = true;
	ops->aac_limit = d_aac_limit;
}
