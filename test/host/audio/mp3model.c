/* SPDX-License-Identifier: MIT */
/* Stands in for the DSP of mp3-dsp (doc/mp3-dsp.md): mp3_synth_run() with its own state, which
 * dsp/mp3/synth.asm matches word for word, and the driver's reset and cookie handling. For
 * direct output it plays each granule's frames into a buffer, as the DSP's FIFO would. Helix's own
 * synthesis (helix-mp3, explicit on the host) is the reference for the frames after a refusal. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/decoder.h>
#include <audiod/helix.h>
#include <audiod/mp3_dsp.h>
#include <audiod/mp3_synth.h>

static struct mp3_synth dsp;
static unsigned calls, count, dequant, refuse, lose, serial;

static int granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	(void)samples;
	if (refuse && ++calls % refuse == 0) {
		if (job)
			count++;
		return -1;
	}
	if (!job)
		return 0; /* whether a job would run: refused like one */
	count++;
	if (job[MP3_JOB_FLAGS] & MP3_JOB_DEQUANT)
		dequant++;
	if (*cookie != serial || !serial || (lose && count % lose == 0)) {
		job[MP3_JOB_FLAGS] |= MP3_JOB_RESET;
		*cookie = ++serial;
	}
	return mp3_synth_run(&dsp, job, words, pcm) < 0 ? -1 : 0;
}

/* Has another stream run a job of its own before every Nth job (0: never). */
void mp3model_lose(unsigned every) {
	lose = every;
}

void mp3model_init(unsigned refuse_every) {
	refuse = refuse_every;
	dec_mp3_dsp_init(granule);
	dec_register(&dec_backend_mp3_dsp);
	dec_register(&dec_helix_mp3);
}

unsigned mp3model_count(void) {
	return count;
}

unsigned mp3model_dequant(void) {
	return dequant;
}

#define DIRECT_MAX (8192 + 2 * 1152)
static struct mp3_synth direct_synth;
static int16_t direct_pcm[DIRECT_MAX * 2];
static size_t direct_len;
static unsigned direct_ch;

static void direct_sink(void *ctx, const struct dec_direct_granule *g) {
	static int16_t buf[2 * MP3_SYNTH_SAMPLES];

	(void)ctx;
	memset(buf, 0, sizeof(buf));
	if (g->job) {
		count++;
		if (g->job[MP3_JOB_FLAGS] & MP3_JOB_DEQUANT)
			dequant++;
		if (mp3_synth_run(&direct_synth, g->job, g->words, buf) < 0)
			memset(buf, 0, sizeof(buf));
	}
	if (g->head + g->frames > MP3_SYNTH_SAMPLES || direct_len + g->frames > DIRECT_MAX)
		abort();
	memcpy(direct_pcm + direct_len * direct_ch, buf + g->head * direct_ch,
	        g->frames * direct_ch * sizeof(int16_t));
	direct_len += g->frames;
}

int mp3model_direct(struct dec *d, unsigned channels) {
	direct_ch = channels;
	return dec_set_direct(d, direct_sink, NULL);
}

/* The frames played since the last call. */
size_t mp3model_played(const int16_t **pcm) {
	size_t n = direct_len;

	*pcm = direct_pcm;
	direct_len = 0;
	return n;
}
