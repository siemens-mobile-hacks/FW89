/* SPDX-License-Identifier: MIT */
/* Stands in for the DSP of aac-dsp and m4a-dsp (doc/aac-dsp.md): aac_synth_run() with its own
 * state, which dsp/aac/synth.asm matches word for word, and the driver's reset and cookie
 * handling. For direct output it plays each half frame into a buffer, as the DSP's FIFO would.
 * Helix's own synthesis (helix-aac, explicit on the host) is the reference for the frames after a
 * refusal. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/aac_dsp.h>
#include <audiod/aac_synth.h>
#include <audiod/decoder.h>
#include <audiod/helix.h>

static struct aac_synth dsp;
static unsigned calls, count, dequant, refuse, lose, serial;
static FILE *dump;

/* Each job as it goes to the DSP: its word count, then its words (native order). */
static void dump_job(const uint16_t *job, size_t words) {
	uint16_t n = (uint16_t)words;

	if (dump && (fwrite(&n, 2, 1, dump) != 1 || fwrite(job, 2, words, dump) != words))
		abort();
}

static int job_run(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	(void)samples;
	if (refuse && ++calls % refuse == 0) {
		if (job)
			count++;
		return -1;
	}
	if (!job)
		return 0; /* whether a job would run: refused like one */
	count++;
	if (job[AAC_JOB_FLAGS] & AAC_JOB_DEQUANT)
		dequant++;
	if (*cookie != serial || !serial || (lose && count % lose == 0)) {
		job[AAC_JOB_FLAGS] |= AAC_JOB_RESET;
		*cookie = ++serial;
	}
	dump_job(job, words);
	return aac_synth_run(&dsp, job, words, pcm) < 0 ? -1 : 0;
}

/* Has another stream run a job of its own before every Nth job (0: never). */
void aacmodel_lose(unsigned every) {
	lose = every;
}

void aacmodel_init(unsigned refuse_every, const char *dump_path) {
	refuse = refuse_every;
	if (dump_path && !(dump = fopen(dump_path, "wb")))
		abort();
	dec_aac_dsp_init(job_run);
	dec_register(&dec_backend_aac_dsp);
	dec_register(&dec_backend_m4a_dsp);
	dec_register(&dec_helix_aac);
	dec_register(&dec_helix_m4a);
}

unsigned aacmodel_count(void) {
	return count;
}

unsigned aacmodel_dequant(void) {
	return dequant;
}

#define DIRECT_MAX (8192 + 2 * AAC_SYNTH_SAMPLES)
static struct aac_synth direct_synth;
static int16_t direct_pcm[DIRECT_MAX * 2];
static size_t direct_len;
static unsigned direct_ch;

static void direct_sink(void *ctx, const struct dec_direct_granule *g) {
	static int16_t buf[2 * AAC_SYNTH_SAMPLES];

	(void)ctx;
	if (g->codec != DEC_DIRECT_AAC)
		abort();
	if (!g->again)
		memset(buf, 0, sizeof(buf));
	if (g->job) {
		count++;
		if (g->job[AAC_JOB_FLAGS] & AAC_JOB_DEQUANT)
			dequant++;
		dump_job(g->job, g->words);
		if (aac_synth_run(&direct_synth, g->job, g->words, buf) < 0)
			memset(buf, 0, sizeof(buf));
	}
	if (g->head + g->frames > AAC_SYNTH_SAMPLES || direct_len + g->frames > DIRECT_MAX)
		abort();
	memcpy(direct_pcm + direct_len * direct_ch, buf + g->head * direct_ch,
	        g->frames * direct_ch * sizeof(int16_t));
	direct_len += g->frames;
}

int aacmodel_direct(struct dec *d, unsigned channels) {
	direct_ch = channels;
	return dec_set_direct(d, direct_sink, NULL);
}

/* The frames played since the last call. */
size_t aacmodel_played(const int16_t **pcm) {
	size_t n = direct_len;

	*pcm = direct_pcm;
	direct_len = 0;
	return n;
}

void aacmodel_end(void) {
	if (dump && fclose(dump))
		abort();
	dump = NULL;
}
