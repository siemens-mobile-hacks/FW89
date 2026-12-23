/* SPDX-License-Identifier: MIT */
/*
 * Helix decodes the bitstream and the Huffman codes; each granule then goes out as a job
 * (audiod/mp3_synth.h): the quantized values and their segments when every magnitude is
 * MP3_SYNTH_MAX_QUANT or less, no segment can pass MP3_SYNTH_COEF_LIMIT and no intensity stereo is
 * coded, Helix's dequantized coefficients otherwise. The DSP runs it through the function
 * dec_mp3_dsp_init() set. A frame that starts while the DSP can't take jobs, and the ARM_FRAMES
 * frames after it, go through Helix's own synthesis: on the ARM mp3_synth_run() can't keep up with
 * 44.1 kHz stereo, while Helix decodes a second of it in 80 ms. A job refused within a frame has
 * mp3_synth_run() give the same PCM on the ARM for the rest of that frame. Each switch restarts the
 * synthesis state, a short transient (doc/mp3-dsp.md). For direct output the jobs go to a sink
 * instead, with the frames of each granule's output the decoder keeps.
 */
#include "mp3_helix_dsp.h"

#include <stdlib.h>
#include <string.h>

#include "audiod/mp3_dsp.h"
#include "audiod/mp3_synth.h"
#include <libhelix-mp3/coder.h>
#include <libhelix-mp3/mp3dec.h>

enum where { NOWHERE, ON_DSP, ON_ARM };

/* About 0.4 s at 44.1 kHz: a busy DSP (GPRS) stays busy for seconds. */
#define ARM_FRAMES 16

struct mp3_dsp {
	struct mp3_synth arm;
	uint16_t job[MP3_JOB_MAX_WORDS];
	size_t words;
	int16_t *pcm;
	unsigned granule;
	unsigned cookie;
	enum where state;
	dec_direct_sink sink;
	void *ctx;
	unsigned front, keep, channels;
	void *helix;
	unsigned arm_frames; /* frames left that Helix synthesizes */
	bool hooked;
};

static dec_mp3_granule dsp_granule;

/* Helix's synthesis state as MP3InitDecoder() leaves it: it is stale after the DSP's granules. */
static void helix_restart(void *helix) {
	MP3DecInfo *m = helix;

	memset(m->IMDCTInfoPS, 0, sizeof(IMDCTInfo));
	memset(m->SubbandInfoPS, 0, sizeof(SubbandInfo));
}

void dec_mp3_dsp_init(dec_mp3_granule granule) {
	dsp_granule = granule;
}

bool dec_mp3_dsp_ready(void) {
	return dsp_granule != NULL;
}

/* Frames [front, front + keep) of the frame's output play: granule g's part of them. */
static void direct(struct mp3_dsp *d, uint16_t *job) {
	unsigned start = d->granule++ * MP3_SYNTH_SAMPLES, from = start, to = start;
	if (d->front > start)
		from = d->front < start + MP3_SYNTH_SAMPLES ? d->front : start + MP3_SYNTH_SAMPLES;
	if (d->front + d->keep > start)
		to = d->front + d->keep < start + MP3_SYNTH_SAMPLES ? d->front + d->keep
		                                                    : start + MP3_SYNTH_SAMPLES;
	struct dec_direct_granule g = {.head = (uint16_t)(from - start),
	        .frames = (uint16_t)(to > from ? to - from : 0)};

	if (job && (job[MP3_JOB_FLAGS] & MP3_JOB_STEREO ? 2u : 1u) != d->channels)
		job = NULL; /* a frame in the other channel mode plays as silence */
	if (job) {
		job[MP3_JOB_FLAGS] &= (uint16_t)~MP3_JOB_RESET;
		if (d->state != ON_DSP)
			job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
		d->state = ON_DSP;
		g.job = job;
		g.words = d->words;
	} else if (!g.frames) {
		return;
	}
	d->sink(d->ctx, &g);
}

static void run(struct mp3_dsp *d) {
	if (d->sink) {
		direct(d, d->job);
		return;
	}
	size_t samples = (d->job[MP3_JOB_FLAGS] & MP3_JOB_STEREO ? 2 : 1) * MP3_SYNTH_SAMPLES;
	int16_t *out = d->pcm + d->granule++ * samples;

	if (dsp_granule && !d->arm_frames) {
		if (dsp_granule(d->job, d->words, out, samples, &d->cookie) == 0) {
			d->state = ON_DSP;
			return;
		}
		d->cookie = 0;
		d->arm_frames = ARM_FRAMES;
	}
	d->job[MP3_JOB_FLAGS] &= (uint16_t)~MP3_JOB_RESET;
	if (d->state != ON_ARM)
		d->job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
	d->state = ON_ARM;
	if (mp3_synth_run(&d->arm, d->job, d->words, out) < 0)
		memset(out, 0, samples * sizeof(*out));
}

static int dequantize(void *ctx, const MP3DspChannel *chs, int nch, int outch, int ms) {
	struct mp3_dsp *d = ctx;
	uint16_t *p = d->job + MP3_JOB_HEADER;

	(void)outch;
	if (nch < 1 || nch > 2)
		return 0;
	d->job[MP3_JOB_FLAGS] =
	        MP3_JOB_DEQUANT | (ms ? MP3_JOB_MS : 0) | (nch == 2 ? MP3_JOB_STEREO : 0);
	for (int c = 0; c < nch; c++) {
		const MP3DspChannel *ch = &chs[c];
		if (ch->nSegs > MP3_SYNTH_SEGMENTS)
			return 0;
		uint16_t *values = p + ch->nSegs * MP3_SEG_WORDS;
		int at = 0;
		for (int g = 0; g < ch->nSegs; g++) {
			const MP3DspSegment *sg = &ch->segs[g];
			unsigned max = 0;
			if (at + sg->len > MP3_SYNTH_SAMPLES)
				return 0;
			for (int i = 0; i < sg->len; i++, at++) {
				int h = ch->huff[at];
				unsigned m = (unsigned)h & 0x7fffffffu;
				if (m > max)
					max = m;
				values[at] = (uint16_t)((m & 0x1ff) | (h < 0 ? 0x8000u : 0));
			}
			if (mp3_synth_segment(p + g * MP3_SEG_WORDS, sg->len, sg->out, sg->stride, sg->gain,
			            max) < 0)
				return 0;
		}
		d->job[MP3_JOB_BLOCK0 + c] = (uint16_t)(ch->blockType | (ch->mixedBlock ? 4 : 0));
		d->job[MP3_JOB_COUNT0 + c] = (uint16_t)at;
		d->job[MP3_JOB_SEGS0 + c] = (uint16_t)ch->nSegs;
		p = values + at;
	}
	d->words = (size_t)(p - d->job);
	run(d);
	return 1;
}

static void synthesize(void *ctx, int ch, int nch, int outch, int *coef, int nz, int block,
        int mixed) {
	struct mp3_dsp *d = ctx;

	(void)outch;
	if (ch == 0) {
		d->job[MP3_JOB_FLAGS] = nch == 2 ? MP3_JOB_STEREO : 0;
		d->words = MP3_JOB_HEADER;
	}
	if (nz < 0)
		nz = 0;
	if (nz > MP3_SYNTH_SAMPLES)
		nz = MP3_SYNTH_SAMPLES;
	d->job[MP3_JOB_BLOCK0 + ch] = (uint16_t)(block | (mixed ? 4 : 0));
	d->job[MP3_JOB_COUNT0 + ch] = (uint16_t)nz;
	d->job[MP3_JOB_SEGS0 + ch] = 0;
	for (int i = 0; i < nz; i++) {
		int32_t v = coef[i];
		if (v >= MP3_SYNTH_COEF_LIMIT)
			v = MP3_SYNTH_COEF_LIMIT - 1;
		else if (v < -MP3_SYNTH_COEF_LIMIT)
			v = -MP3_SYNTH_COEF_LIMIT;
		d->job[d->words++] = (uint16_t)v;
		d->job[d->words++] = (uint16_t)((uint32_t)v >> 16);
	}
	if (ch == nch - 1)
		run(d);
}

static const MP3DspOps ops = {.dequantize = dequantize, .synthesize = synthesize};

struct mp3_dsp *mp3_dsp_new(void) {
	return calloc(1, sizeof(struct mp3_dsp));
}

void mp3_dsp_free(struct mp3_dsp *d) {
	free(d);
}

void mp3_dsp_attach(struct mp3_dsp *d, void *helix) {
	MP3SetDsp(helix, &ops, d);
	d->helix = helix;
	d->hooked = true;
	d->arm_frames = 0;
	d->state = NOWHERE;
	d->cookie = 0;
}

void mp3_dsp_direct(struct mp3_dsp *d, dec_direct_sink sink, void *ctx) {
	d->sink = sink;
	d->ctx = ctx;
	d->state = NOWHERE;
	d->arm_frames = 0;
	if (!d->hooked)
		MP3SetDsp(d->helix, &ops, d);
	d->hooked = true;
}

void mp3_dsp_frame(struct mp3_dsp *d, int16_t *pcm, unsigned front, unsigned keep,
        unsigned channels) {
	d->pcm = pcm;
	d->granule = 0;
	d->front = front;
	d->keep = keep;
	d->channels = channels;
	if (!d->sink && !d->arm_frames && dsp_granule && dsp_granule(NULL, 0, NULL, 0, &d->cookie))
		d->arm_frames = ARM_FRAMES + 1;
	bool helix = !d->sink && d->arm_frames;
	if (helix)
		d->arm_frames--;
	if (helix == d->hooked) {
		if (helix)
			helix_restart(d->helix);
		MP3SetDsp(d->helix, helix ? NULL : &ops, helix ? NULL : d);
		d->hooked = !helix;
		d->state = NOWHERE;
	}
}

void mp3_dsp_frame_end(struct mp3_dsp *d, unsigned samples) {
	while (d->sink && d->granule < samples / MP3_SYNTH_SAMPLES)
		direct(d, NULL);
}
