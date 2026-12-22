/* SPDX-License-Identifier: MIT */
/*
 * decfuzz: damages a valid file in many ways and decodes each copy through the registry, with
 * seeks. Run under AddressSanitizer and UBSan: the test passes when nothing crashes, nothing
 * leaks and every call returns. Deterministic for a given seed.
 *
 *   decfuzz FILE [ITERATIONS [SEED [BACKEND [direct]]]]
 *
 * BACKEND: that one instead of the ones the host picks; the phone's (helix-*, *-dsp) run on the
 * C models of the DSP. direct: its granules go to those models, as direct output's do
 * (doc/mp3-dsp.md), and must hold the frames the decoder counted.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/aac_synth.h"
#include "audiod/decoder.h"
#include "audiod/mp3_synth.h"
#include "flacmodel.h"
#include "memcount.h"

void mp3model_init(unsigned refuse_every);
void aacmodel_init(unsigned refuse_every, const char *dump_path);

#define MAX_FRAMES (48000L * 4)

static uint64_t rng_state;

static uint32_t rnd(void) {
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return (uint32_t)(rng_state >> 16);
}

static uint32_t below(uint32_t n) {
	return n ? rnd() % n : 0;
}

/* Damages buf[0..*len) in place; may shorten it. Returns a name for the log. */
static const char *mutate(uint8_t *buf, size_t *len, size_t orig) {
	size_t n = *len;
	switch (below(7)) {
		case 0:
			*len = below((uint32_t)orig);
			return "truncate";
		case 1:
			*len = orig > 64 ? orig - 1 - below(64) : orig;
			return "truncate-end";
		case 2:
			for (uint32_t k = 1 + below(16); k--;)
				buf[below((uint32_t)n)] ^= (uint8_t)(1u << below(8));
			return "bitflip";
		case 3: {
			size_t at = below((uint32_t)n), run = 1 + below(512);
			for (size_t i = at; i < n && i < at + run; i++)
				buf[i] = (uint8_t)rnd();
			return "random-run";
		}
		case 4: {
			/* Damage the first 4 KiB: headers, tables, side info. */
			for (uint32_t k = 1 + below(8); k--;)
				buf[below(n < 4096 ? (uint32_t)n : 4096)] = (uint8_t)rnd();
			return "header";
		}
		case 5: {
			size_t at = below((uint32_t)n), run = 1 + below(4096);
			if (at + run > n)
				run = n - at;
			memset(buf + at, below(2) ? 0xFF : 0x00, run);
			return "fill";
		}
		default: {
			/* Cut a piece out of the middle. */
			size_t at = below((uint32_t)n), run = 1 + below(2048);
			if (at + run > n)
				run = n - at;
			memmove(buf + at, buf + at + run, n - at - run);
			*len = n - run;
			return "cut";
		}
	}
}

static int16_t pcm[4096 * 2];
static struct flacmodel flac;
static size_t sunk; /* frames the sink was given since the last seek */

static void sink(void *ctx, const struct dec_direct_granule *g) {
	static struct mp3_synth mp3;
	static struct aac_synth aac;
	static int16_t out[2 * DEC_FLAC_DSP_MAX_BLOCK];
	unsigned int samples = g->codec == DEC_DIRECT_AAC ? AAC_SYNTH_SAMPLES : MP3_SYNTH_SAMPLES;
	unsigned int max = g->codec == DEC_DIRECT_AAC ? AAC_JOB_MAX_WORDS : MP3_JOB_MAX_WORDS;

	(void)ctx;
	if (g->codec == DEC_DIRECT_FLAC) {
		const uint16_t *w = g->job;
		const struct dec_flac_frame f = {.data = (const uint8_t *)(w + 4), .len = w[0],
		        .header_len = w[1], .blocksize = w[2], .assignment = w[3] & 15,
		        .channels = (w[3] >> 4) & 15, .bps = w[3] >> 8};
		samples = f.blocksize;
		max = 4 + (DEC_FLAC_DSP_MAX_FRAME + 1) / 2;
		if (samples > DEC_FLAC_DSP_MAX_BLOCK || f.len > (g->words - 4) * 2)
			abort();
		flacmodel_frame(&flac, &f, out);
	} else if (g->job && g->codec == DEC_DIRECT_AAC) {
		aac_synth_run(&aac, g->job, g->words, out);
	} else if (g->job) {
		mp3_synth_run(&mp3, g->job, g->words, out);
	}
	if (g->head + g->frames > samples || g->words > max)
		abort();
	sunk += g->frames;
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: decfuzz FILE [ITERATIONS [SEED]]\n");
		return 2;
	}
	long iters = argc > 2 ? strtol(argv[2], NULL, 0) : 200;
	rng_state = argc > 3 ? strtoull(argv[3], NULL, 0) : 0x9E3779B97F4A7C15ull;
	if (rng_state == 0)
		rng_state = 1;

	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *orig = malloc((size_t)size + 1), *buf = malloc((size_t)size + 1);
	if (!orig || !buf || fread(orig, 1, (size_t)size, f) != (size_t)size)
		return 2;
	fclose(f);

	const struct dec_backend *backend = NULL;
	bool direct = argc > 5 && !strcmp(argv[5], "direct");
	dec_register_arm();
	if (argc > 4) {
		const struct dec_flac_dsp_ops ops = {.frame = flacmodel_frame, .ctx = &flac};
		mp3model_init(0);
		aacmodel_init(0, NULL);
		dec_flac_dsp_init(&ops);
		dec_register(&dec_backend_flac_dsp);
		backend = dec_backend_named(argv[4]);
		if (!backend)
			return 2;
	}
	unsigned opened = 0, failed = 0;
	for (long it = 0; it < iters; it++) {
		size_t len = (size_t)size;
		memcpy(buf, orig, len);
		const char *what = mutate(buf, &len, (size_t)size);
		struct dec_mem_reader mr;
		struct dec *d;
		size_t base = memcount_current();
		dec_reader_mem(&mr, buf, len);
		int r = backend ? dec_open_with(&d, &mr.r, argv[1], backend) : dec_open(&d, &mr.r, argv[1]);
		if (r != DEC_OK) {
			failed++;
		} else {
			struct dec_info info;
			long total = 0;
			opened++;
			dec_get_info(d, &info);
			size_t chunk = 1 + below(4096);
			if (direct) {
				chunk = 2048; /* the player's */
				if (dec_set_direct(d, sink, NULL) != DEC_OK)
					return 1;
			}
			for (int round = 0; round < 3; round++) {
				long frames = 0;
				sunk = 0;
				while (frames < MAX_FRAMES / 3) {
					long n = dec_decode(d, pcm, chunk);
					if (n <= 0)
						break;
					if ((size_t)n > chunk) {
						fprintf(stderr, "decfuzz: %s: decode returned %ld > %zu\n", what, n, chunk);
						return 1;
					}
					frames += n;
					/* A FLAC frame goes to the sink whole, before the decoder has counted it. */
					size_t ahead = info.format == TAGS_FMT_FLAC ? DEC_FLAC_DSP_MAX_BLOCK : 0;
					if (direct && (sunk < (size_t)frames || sunk > (size_t)frames + ahead)) {
						fprintf(stderr, "decfuzz: %s: %zu frames in granules, %ld decoded\n", what,
						        sunk, frames);
						return 1;
					}
				}
				total += frames;
				uint32_t to = below(info.duration_ms ? info.duration_ms + 2000 : 60000);
				dec_seek(d, to);
			}
			(void)total;
			dec_close(d);
		}
		if (memcount_current() != base) {
			fprintf(stderr, "decfuzz: iteration %ld (%s) leaked %zu bytes\n", it, what,
			        memcount_current() - base);
			return 1;
		}
	}
	printf("{\"iterations\": %ld, \"opened\": %u, \"rejected\": %u}\n", iters, opened, failed);
	free(orig);
	free(buf);
	return 0;
}
