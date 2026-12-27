/* SPDX-License-Identifier: MIT */
/*
 * Helix decodes the bitstream and the Huffman codes; each granule then goes out as a job
 * (audiod/mp3_synth.h): the quantized values and their segments when every magnitude is
 * MP3_SYNTH_MAX_QUANT or less, no segment can pass MP3_SYNTH_COEF_LIMIT and no intensity stereo is
 * coded, Helix's dequantized coefficients otherwise. The DSP runs it through the function
 * dec_mp3_dsp_init() set. While the DSP can't take jobs Helix's own synthesis runs: for the rest of
 * a frame from the jobs (one was refused), then for ARM_FRAMES frames without them.
 * A granule's PCM depends on the two granules before it, so whoever takes over runs those first:
 * Helix the last two jobs, silently; the DSP the first two after its return, whose PCM is
 * Helix's. For direct output the jobs go to a sink instead, with the frames of each granule's
 * output the decoder keeps.
 */
#include "mp3_helix_dsp.h"

#include <stdlib.h>
#include <string.h>

#include "audiod/mp3_dsp.h"
#include "audiod/mp3_synth.h"
#include <libhelix-mp3/coder.h>
#include <libhelix-mp3/mp3dec.h>

/* About 0.4 s at 44.1 kHz: a busy DSP (GPRS) stays busy for seconds. */
#define ARM_FRAMES 16

/* The granules before one that its PCM depends on: one for the overlap, and one that reaches
 * further back through the polyphase window. */
#define HISTORY 2

struct mp3_dsp {
	uint16_t jobs[HISTORY + 1][MP3_JOB_MAX_WORDS];
	size_t job_words[HISTORY + 1];
	uint16_t *job;    /* this granule's, jobs[at] */
	unsigned at;
	unsigned past;    /* the jobs of the granules before it that are still there */
	bool helix_ready; /* Helix's synthesis has the state the next granule needs */
	unsigned priming; /* granules until the DSP's has it */
	int16_t *pcm;
	unsigned granule;
	unsigned cookie;
	bool started; /* direct output: the DSP has the stream's state */
	dec_direct_sink sink;
	void *ctx;
	unsigned front, keep, channels;
	void *helix;
	unsigned arm_frames; /* frames left that Helix synthesizes */
	bool hooked;
};

static dec_mp3_granule dsp_granule;

void dec_mp3_dsp_init(dec_mp3_granule granule) {
	dsp_granule = granule;
}

bool dec_mp3_dsp_ready(void) {
	return dsp_granule != NULL;
}

/* Runs a job through Helix's synthesis; granule: a place in its side info that is free. */
static void helix_run(MP3DecInfo *m, const uint16_t *job, size_t words, unsigned granule,
        int16_t *out) {
	SideInfo *side = m->SideInfoPS;
	HuffmanInfo *h = m->HuffmanInfoPS;

	if (mp3_synth_coefs(job, words, h->huffDecBuf[0], h->huffDecBuf[1]) != m->nChans) {
		memset(out, 0, (size_t)m->nChans * MP3_SYNTH_SAMPLES * sizeof(*out));
		return;
	}
	for (int ch = 0; ch < m->nChans; ch++) {
		const int *x = h->huffDecBuf[ch];
		int bound = 0;
		unsigned bits = 0;
		for (int i = 0; i < MP3_SYNTH_SAMPLES; i++) {
			if (x[i])
				bound = i + 1;
			bits |= (unsigned)(x[i] < 0 ? -x[i] : x[i]);
		}
		h->nonZeroBound[ch] = bound;
		h->gb[ch] = bits ? __builtin_clz(bits) - 1 : 31;
		side->sis[granule][ch].blockType = job[MP3_JOB_BLOCK0 + ch] & 3;
		side->sis[granule][ch].mixedBlock = job[MP3_JOB_BLOCK0 + ch] >> 2 & 1;
		IMDCT(m, (int)granule, ch);
	}
	Subband(m, out);
}

/* Gives Helix's synthesis the state the DSP has; scratch: room for a granule's PCM. */
static void helix_catch_up(struct mp3_dsp *d, unsigned granule, int16_t *scratch) {
	MP3DecInfo *m = d->helix;

	if (d->helix_ready)
		return;
	memset(m->IMDCTInfoPS, 0, sizeof(IMDCTInfo));
	memset(m->SubbandInfoPS, 0, sizeof(SubbandInfo));
	for (unsigned n = d->past; n; n--) {
		unsigned i = (d->at + HISTORY + 1 - n) % (HISTORY + 1);
		helix_run(m, d->jobs[i], d->job_words[i], granule, scratch);
	}
	d->helix_ready = true;
}

static void leave_dsp(struct mp3_dsp *d, unsigned frames) {
	d->arm_frames = frames;
	d->cookie = 0; /* its state is out of date when it comes back */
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
		if (!d->started)
			job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
		d->started = true;
		g.job = job;
		g.words = d->job_words[d->at];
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
	size_t words = d->job_words[d->at];
	unsigned granule = d->granule++;
	int16_t *out = d->pcm + granule * samples;

	if (!d->arm_frames) {
		unsigned had = d->cookie;
		if (dsp_granule(d->job, words, out, samples, &d->cookie) != 0)
			leave_dsp(d, ARM_FRAMES);
		else if (!had || d->cookie != had) /* it began from silence */
			d->priming = d->helix_ready || d->past ? HISTORY : 0;
	}
	if (d->arm_frames || d->priming) {
		helix_catch_up(d, granule, out);
		helix_run(d->helix, d->job, words, granule, out);
		if (d->priming)
			d->priming--;
	} else {
		d->helix_ready = false;
	}
	d->at = (d->at + 1) % (HISTORY + 1);
	d->job = d->jobs[d->at];
	if (d->past < HISTORY)
		d->past++;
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
	d->job_words[d->at] = (size_t)(p - d->job);
	run(d);
	return 1;
}

static void synthesize(void *ctx, int ch, int nch, int outch, int *coef, int nz, int block,
        int mixed) {
	struct mp3_dsp *d = ctx;
	size_t *words = &d->job_words[d->at];

	(void)outch;
	if (ch == 0) {
		d->job[MP3_JOB_FLAGS] = nch == 2 ? MP3_JOB_STEREO : 0;
		*words = MP3_JOB_HEADER;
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
		d->job[(*words)++] = (uint16_t)v;
		d->job[(*words)++] = (uint16_t)((uint32_t)v >> 16);
	}
	if (ch == nch - 1)
		run(d);
}

static const MP3DspOps ops = {.dequantize = dequantize, .synthesize = synthesize};

static void set_hook(struct mp3_dsp *d, bool on) {
	MP3SetDsp(d->helix, on ? &ops : NULL, on ? d : NULL);
	d->hooked = on;
}

struct mp3_dsp *mp3_dsp_new(void) {
	struct mp3_dsp *d = calloc(1, sizeof(*d));

	if (d)
		d->job = d->jobs[0];
	return d;
}

void mp3_dsp_free(struct mp3_dsp *d) {
	free(d);
}

void mp3_dsp_attach(struct mp3_dsp *d, void *helix) {
	d->helix = helix;
	set_hook(d, true);
	d->arm_frames = 0;
	d->past = 0;
	d->priming = 0;
	d->helix_ready = false;
	d->started = false;
	d->cookie = 0;
}

void mp3_dsp_direct(struct mp3_dsp *d, dec_direct_sink sink, void *ctx) {
	d->sink = sink;
	d->ctx = ctx;
	mp3_dsp_attach(d, d->helix);
}

void mp3_dsp_frame(struct mp3_dsp *d, int16_t *pcm, unsigned front, unsigned keep,
        unsigned channels) {
	d->pcm = pcm;
	d->granule = 0;
	d->front = front;
	d->keep = keep;
	d->channels = channels;
	if (d->sink)
		return;
	if (!d->arm_frames && dsp_granule(NULL, 0, NULL, 0, &d->cookie))
		leave_dsp(d, ARM_FRAMES + 1);
	bool helix = d->arm_frames;
	if (helix)
		d->arm_frames--;
	if (helix == d->hooked) {
		if (helix) {
			helix_catch_up(d, 0, pcm);
			d->past = 0; /* the granules Helix decodes alone leave no jobs */
			d->priming = 0;
		}
		set_hook(d, !helix);
	}
}

void mp3_dsp_frame_end(struct mp3_dsp *d, unsigned samples) {
	while (d->sink && d->granule < samples / MP3_SYNTH_SAMPLES)
		direct(d, NULL);
}
