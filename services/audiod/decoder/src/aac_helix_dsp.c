/* SPDX-License-Identifier: MIT */
/*
 * Helix decodes the bitstream and the Huffman codes; each frame's channel element then goes out
 * as one job (audiod/aac_synth.h): its quantized values, bands, TNS filters and stereo bands, or,
 * for an element Helix's dequantizer must take (PNS, values that would overflow), Helix's
 * coefficients after its stereo processing and TNS. The DSP runs it through the function
 * dec_aac_dsp_init() set. As for MP3 (mp3_helix_dsp.c), a frame that starts while the DSP can't
 * take jobs and the ARM_FRAMES after it go through Helix's own synthesis, and a job refused
 * within a frame has aac_synth_run() give the same PCM on the ARM; each switch hands the overlap
 * over (doc/aac-dsp.md). For direct output the jobs go to a sink instead, each frame's output in
 * two halves.
 */
#include "aac_helix_dsp.h"

#include <stdlib.h>
#include <string.h>

#include "audiod/aac_dsp.h"
#include "audiod/aac_synth.h"
#include <libhelix-aac/aacdec.h>
#include <libhelix-aac/coder.h>

/* Which synthesis has the overlap the next frame needs. */
enum where { NOWHERE, ON_DSP, ON_ARM, ON_HELIX };

/* About 0.4 s at 44.1 kHz: a busy DSP (GPRS) stays busy for seconds. */
#define ARM_FRAMES 16
#define HALF       (AAC_SYNTH_SAMPLES / 2)

struct aac_dsp {
	struct aac_synth arm;
	uint16_t jobs[2][AAC_JOB_MAX_WORDS];
	uint16_t *job, *last; /* this frame's, and the last one the DSP ran for the ARM */
	size_t words, last_words;
	uint16_t *at; /* the next channel's words (coefficients) */
	bool taken;   /* dequantize() took this frame's element */
	bool ran;     /* this frame's job went out */
	int16_t *pcm;
	unsigned cookie;
	enum where state;
	dec_direct_sink sink;
	void *ctx;
	unsigned front, keep, channels;
	void *helix;
	unsigned arm_frames; /* frames left that Helix synthesizes */
	bool hooked;
	uint16_t values[AAC_SYNTH_SAMPLES];
	uint16_t patches[AAC_PATCH_WORDS * AAC_SYNTH_SAMPLES];
};

static dec_aac_job dsp_job;
static const AACDspOps ops;

void dec_aac_dsp_init(dec_aac_job job) {
	dsp_job = job;
}

bool dec_aac_dsp_ready(void) {
	return dsp_job != NULL;
}

static int16_t sat16(int v) {
	return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* Helix's overlap is PCM with FBITS_OUT_IMDCT fractional bits, d->arm's PCM / 2. */
#define OVERLAP_SHIFT (FBITS_OUT_IMDCT + 1)

/* Brings the overlap the next frame needs into d->arm, whoever has it. */
static void overlap_to_arm(struct aac_dsp *d) {
	PSInfoBase *psi = ((AACDecInfo *)d->helix)->psInfoBase;
	_Static_assert(sizeof(d->patches) >= 2 * AAC_SYNTH_SAMPLES * sizeof(int16_t), "scratch PCM");

	switch (d->state) {
		case ON_ARM:
			return;
		case ON_DSP:
			/* A frame's overlap depends on that frame alone; its PCM has been played. */
			d->last[AAC_JOB_FLAGS] |= AAC_JOB_RESET;
			if (aac_synth_run(&d->arm, d->last, d->last_words, (int16_t *)d->patches) < 0)
				aac_synth_reset(&d->arm);
			break;
		case ON_HELIX:
			for (unsigned ch = 0; ch < d->channels; ch++)
				for (unsigned i = 0; i < AAC_SYNTH_SAMPLES; i++)
					d->arm.ov[ch][i] = sat16(
					        (psi->overlap[ch][i] + (1 << (OVERLAP_SHIFT - 1))) >> OVERLAP_SHIFT);
			break;
		case NOWHERE:
			aac_synth_reset(&d->arm);
			break;
	}
	d->state = ON_ARM;
}

static void overlap_to_helix(struct aac_dsp *d) {
	PSInfoBase *psi = ((AACDecInfo *)d->helix)->psInfoBase;

	overlap_to_arm(d);
	for (unsigned ch = 0; ch < d->channels; ch++)
		for (unsigned i = 0; i < AAC_SYNTH_SAMPLES; i++)
			psi->overlap[ch][i] = d->arm.ov[ch][i] * (1 << OVERLAP_SHIFT);
	d->state = ON_HELIX;
}

/* The DSP ran the frame from a fresh overlap: adds the one it should have had. */
static void add_overlap(struct aac_dsp *d) {
	if (d->state == NOWHERE)
		return;
	overlap_to_arm(d);
	for (unsigned ch = 0; ch < d->channels; ch++)
		for (unsigned i = 0; i < AAC_SYNTH_SAMPLES; i++) {
			int16_t *v = &d->pcm[i * d->channels + ch];
			*v = sat16(*v + 2 * d->arm.ov[ch][i]);
		}
}

static void set_hook(struct aac_dsp *d, bool on) {
	AACSetDsp(d->helix, on ? &ops : NULL, on ? d : NULL);
	d->hooked = on;
}

/* The frame's output [from, to) of the kept frames within [start, start + HALF). */
static struct dec_direct_granule half(const struct aac_dsp *d, unsigned start) {
	unsigned from = d->front > start ? d->front : start, end = d->front + d->keep;
	unsigned to = end < start + HALF ? end : start + HALF;
	return (struct dec_direct_granule){.head = (uint16_t)from,
	        .frames = (uint16_t)(to > from ? to - from : 0), .codec = DEC_DIRECT_AAC};
}

static void direct(struct aac_dsp *d, uint16_t *job) {
	struct dec_direct_granule g = half(d, 0), h = half(d, HALF);

	if (job && (job[AAC_JOB_FLAGS] & AAC_JOB_STEREO ? 2u : 1u) != d->channels)
		job = NULL;
	if (job) {
		job[AAC_JOB_FLAGS] &= (uint16_t)~AAC_JOB_RESET;
		if (d->state != ON_DSP)
			job[AAC_JOB_FLAGS] |= AAC_JOB_RESET;
		d->state = ON_DSP;
		g.job = job;
		g.words = d->words;
		h.again = true;
	}
	if (g.job || g.frames)
		d->sink(d->ctx, &g);
	if (h.frames)
		d->sink(d->ctx, &h);
}

static void run(struct aac_dsp *d) {
	size_t samples = d->channels * (size_t)AAC_SYNTH_SAMPLES;

	d->ran = true;
	d->words = aac_synth_job_words(d->job);
	if (d->sink) {
		direct(d, d->words ? d->job : NULL);
		return;
	}
	if (d->words && dsp_job && !d->arm_frames) {
		unsigned had = d->cookie;
		if (dsp_job(d->job, d->words, d->pcm, samples, &d->cookie) == 0) {
			if (!had || d->cookie != had)
				add_overlap(d);
			uint16_t *job = d->job;
			d->job = d->last;
			d->last = job;
			d->last_words = d->words;
			d->state = ON_DSP;
			return;
		}
		d->arm_frames = ARM_FRAMES;
	}
	overlap_to_arm(d);
	d->cookie = 0;
	d->job[AAC_JOB_FLAGS] &= (uint16_t)~AAC_JOB_RESET;
	if (aac_synth_run(&d->arm, d->job, d->words, d->pcm) < 0) {
		aac_synth_reset(&d->arm);
		memset(d->pcm, 0, samples * sizeof(*d->pcm));
	}
}

static uint16_t span(int pos, int windows) {
	return (uint16_t)(pos | (windows - 1) << AAC_SEG_WINDOWS_SHIFT);
}

/* One channel's segments, values and patches at p: the words after them, NULL to decline. */
static uint16_t *channel(struct aac_dsp *d, const AACDspElement *el, int ch, uint16_t *p,
        uint16_t *end) {
	unsigned values = 0, patches = 0, segs = 0;
	uint16_t *seg = p;

	for (int b = 0; b < el->nBands[ch]; b++) {
		const AACDspBand *band = &el->bands[ch][b];
		/* Below the gain floor only the values above AAC_VALUE_MAX aren't zeros. */
		bool quiet = band->gain < AAC_SYNTH_GAIN_MIN;
		unsigned max = 0;
		for (int w = 0; w < band->windows; w++) {
			for (int i = 0; i < band->len; i++) {
				int at = band->pos + 128 * w + i, q = el->coef[ch][at];
				unsigned m = q < 0 ? (unsigned)-q : (unsigned)q;
				uint16_t sign = q < 0 ? AAC_VALUE_SIGN : 0;
				if (m > AAC_VALUE_MAX) {
					int32_t v = aac_synth_big(m, band->gain, q < 0);
					uint16_t *pt = d->patches + AAC_PATCH_WORDS * patches++;
					pt[0] = (uint16_t)at;
					pt[1] = (uint16_t)v;
					pt[2] = (uint16_t)((uint32_t)v >> 16);
					m = 0;
				}
				max = m > max ? m : max;
				if (!quiet)
					d->values[values++] = (uint16_t)(m | sign);
			}
		}
		if (quiet)
			continue;
		if (seg + AAC_SEG_WORDS > end ||
		        aac_synth_segment(seg, band->pos, band->windows, band->len, band->gain, max) < 0)
			return NULL;
		seg += AAC_SEG_WORDS;
		segs++;
	}
	if (seg + values + AAC_PATCH_WORDS * patches > end)
		return NULL;
	memcpy(seg, d->values, values * sizeof(*seg));
	seg += values;
	memcpy(seg, d->patches, AAC_PATCH_WORDS * patches * sizeof(*seg));
	seg += AAC_PATCH_WORDS * patches;
	uint16_t *tns = seg;
	for (int f = 0; f < el->nTns[ch]; f++) {
		const AACDspTnsFilter *t = &el->tns[ch][f];
		if (seg + AAC_TNS_WORDS + t->order > end)
			return NULL;
		size_t n = aac_synth_tns(seg, t->start, t->len, t->dir, t->order, t->lpc);
		if (!n)
			return NULL;
		seg += n;
	}
	d->job[AAC_JOB_COUNT0 + ch] = (uint16_t)values;
	d->job[AAC_JOB_SEGS0 + ch] = (uint16_t)segs;
	d->job[AAC_JOB_PATCH0 + ch] = (uint16_t)patches;
	d->job[AAC_JOB_TNS0 + ch] = (uint16_t)(seg - tns);
	return seg;
}

static int dequantize(void *ctx, const AACDspElement *el) {
	struct aac_dsp *d = ctx;
	uint16_t *p = d->job + AAC_JOB_HEADER, *end = d->job + AAC_JOB_MAX_WORDS;

	if (el->downmix || (unsigned)el->nChans != d->channels)
		return 0;
	memset(d->job, 0, AAC_JOB_HEADER * sizeof(*d->job));
	d->job[AAC_JOB_FLAGS] = AAC_JOB_DEQUANT | (el->nChans == 2 ? AAC_JOB_STEREO : 0);
	for (int ch = 0; ch < el->nChans; ch++)
		if (!(p = channel(d, el, ch, p, end)))
			return 0;
	for (int b = 0; b < el->nStereo; b++, p += AAC_ST_WORDS) {
		const AACDspStereoBand *st = &el->stereo[b];
		if (p + AAC_ST_WORDS > end)
			return 0;
		p[0] = span(st->pos, st->windows);
		p[1] = (uint16_t)st->len;
		p[2] = p[3] = 0;
		if (st->intensity)
			aac_synth_intensity(st->sf, st->negative, &p[2], &p[3]);
	}
	d->job[AAC_JOB_STEREO_BANDS] = (uint16_t)el->nStereo;
	d->taken = true;
	return 1;
}

/* Helix's coefficients of one channel: an exponent per 16, 16-bit mantissas. */
static void coefficients(struct aac_dsp *d, int ch, const int *coef) {
	unsigned count = AAC_SYNTH_SAMPLES, groups;
	uint16_t *p = d->at;

	while (count && !coef[count - 1])
		count--;
	groups = (count + 15) / 16;
	for (unsigned g = 0; g < groups; g++) {
		int64_t big = 0;
		for (unsigned i = 16 * g; i < 16 * g + 16 && i < count; i++) {
			int64_t m = coef[i] < 0 ? -(int64_t)coef[i] - 1 : coef[i];
			big = m > big ? m : big;
		}
		unsigned e = 0;
		while ((big >> e) > 32767)
			e++;
		p[g] = (uint16_t)e;
		for (unsigned i = 16 * g; i < 16 * g + 16 && i < count; i++)
			p[groups + i] = (uint16_t)(int16_t)(coef[i] >> e);
	}
	d->job[AAC_JOB_COUNT0 + ch] = (uint16_t)count;
	d->job[AAC_JOB_SEGS0 + ch] = (uint16_t)groups;
	d->at = p + groups + count;
}

static int transform(void *ctx, int chOut, int outChans, int *coef, int winSequence,
        int winShape, int prevWinShape, short *pcm) {
	struct aac_dsp *d = ctx;

	if ((unsigned)outChans != d->channels || chOut < 0 || chOut >= outChans)
		return 0; /* not with an element dequantize() took: it matched the stream */
	if (chOut == 0) {
		d->pcm = pcm;
		if (!d->taken) {
			memset(d->job, 0, AAC_JOB_HEADER * sizeof(*d->job));
			d->job[AAC_JOB_FLAGS] = d->channels == 2 ? AAC_JOB_STEREO : 0;
			d->at = d->job + AAC_JOB_HEADER;
		}
	}
	d->job[AAC_JOB_WIN0 + chOut] =
	        (uint16_t)((winSequence & 3) | (winShape & 1) << 2 | (prevWinShape & 1) << 3);
	if (!d->taken)
		coefficients(d, chOut, coef);
	if ((unsigned)chOut == d->channels - 1)
		run(d);
	return 1;
}

static const AACDspOps ops = {.dequantize = dequantize, .transform = transform};

struct aac_dsp *aac_dsp_new(void) {
	struct aac_dsp *d = calloc(1, sizeof(*d));

	if (d) {
		d->job = d->jobs[0];
		d->last = d->jobs[1];
	}
	return d;
}

void aac_dsp_free(struct aac_dsp *d) {
	free(d);
}

void aac_dsp_attach(struct aac_dsp *d, void *helix, unsigned channels) {
	d->helix = helix;
	d->channels = channels;
	d->arm_frames = 0;
	d->state = NOWHERE;
	d->cookie = 0;
	set_hook(d, true);
}

void aac_dsp_direct(struct aac_dsp *d, dec_direct_sink sink, void *ctx) {
	d->sink = sink;
	d->ctx = ctx;
	d->state = NOWHERE;
	d->arm_frames = 0;
	if (!d->hooked)
		set_hook(d, true);
}

void aac_dsp_frame(struct aac_dsp *d, unsigned front, unsigned keep) {
	d->front = front;
	d->keep = keep;
	d->taken = d->ran = false;
	if (!d->sink && !d->arm_frames && dsp_job && dsp_job(NULL, 0, NULL, 0, &d->cookie))
		d->arm_frames = ARM_FRAMES + 1;
	bool helix = !d->sink && d->arm_frames;
	if (helix)
		d->arm_frames--;
	if (helix == d->hooked) {
		if (helix) {
			overlap_to_helix(d);
			d->cookie = 0;
		}
		set_hook(d, !helix);
	}
}

void aac_dsp_frame_end(struct aac_dsp *d) {
	if (d->sink && !d->ran)
		direct(d, NULL);
}
