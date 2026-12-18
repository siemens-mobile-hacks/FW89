/* SPDX-License-Identifier: MIT */
/*
 * dsp/mp3's program in Teakra against mp3_synth_run() (doc/mp3-dsp.md): random jobs of every
 * block type, mixed blocks, both input paths, mid/side and extreme values must give the same PCM,
 * word for word. A loop at P:0000 stands in for the stock idle loop and its hook. Then direct
 * output, stereo and mono: parts of jobs' PCM and silence go into the FIFO, and block requests
 * must give the model's FIFO at the ramped gain, zeros after it.
 *
 *   test_mp3_teakra CONTAINER [JOBS]   CONTAINER: dsp/mp3/gen.py --container
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/mp3_synth.h>
#include <teakra/teakra_c.h>

#include "dsp_mp3_code.h"

#define JOB_ADDR     FW89_DSP_MP3_CORE_JOB
#define PENDING_ADDR FW89_DSP_MP3_CORE_PENDING
#define DONE_ADDR    FW89_DSP_MP3_CORE_DONE
#define MAGIC        FW89_DSP_MP3_CORE_MAGIC
#define STEP         1000
#define TIMEOUT      5000000
#define BLOCK        640
#define REQ          FW89_DSP_MP3_CORE_REQ
#define TAKE         (FW89_DSP_MP3_CORE_REQ + 1)
#define ACK          (FW89_DSP_MP3_CORE_REQ + 2)
#define GAIN         FW89_DSP_MP3_CORE_GAIN
#define PCMBUF       0xd6dbu
#define FIFO_WORDS   FW89_DSP_MP3_CORE_FIFO_WORDS

static uint32_t seed = 1;

static uint32_t rnd(void) {
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static int load(TeakraContext *t, const char *path) {
	static uint16_t w[1 << 18];
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	size_t n = fread(w, 2, sizeof(w) / 2, f);
	fclose(f);
	size_t i = 0;
	while (i + 3 <= n) {
		uint16_t kind = w[i], addr = w[i + 1], len = w[i + 2];
		if (kind > 1 || i + 3 + len > n)
			return -1;
		for (unsigned k = 0; k < len; k++) {
			if (kind == 0)
				Teakra_ProgramWrite(t, (uint32_t)(addr + k), w[i + 3 + k]);
			else
				Teakra_DataWrite(t, (uint16_t)(addr + k), w[i + 3 + k], true);
		}
		i += 3 + len;
	}
	return n && i == n ? 0 : -1;
}

static size_t coefficients(uint16_t *p, int count, bool big) {
	for (int i = 0; i < count; i++) {
		int32_t v = big ? (int32_t)(rnd() % (2u * MP3_SYNTH_COEF_LIMIT)) - MP3_SYNTH_COEF_LIMIT
		                : (int32_t)(rnd() % (1u << 20)) - (1 << 19);
		*p++ = (uint16_t)v;
		*p++ = (uint16_t)((uint32_t)v >> 16);
	}
	return 2 * (size_t)count;
}

/* Segments over a prefix of the granule, every value or every third. */
static size_t quantized(uint16_t *p, int count, bool big, uint16_t *values, uint16_t *segs) {
	int n = 0, at = 0, vals = 0;
	uint16_t buf[MP3_SYNTH_SAMPLES];

	while (at < count && n < MP3_SYNTH_SEGMENTS) {
		int len = 1 + (int)(rnd() % 40), stride = rnd() & 1 ? 3 : 1;
		if (stride == 3)
			len = at + 3 * len > MP3_SYNTH_SAMPLES ? (MP3_SYNTH_SAMPLES - at) / 3 : len;
		else if (at + len > count)
			len = count - at;
		if (len <= 0)
			break;
		unsigned max = 0;
		for (int i = 0; i < len; i++) {
			unsigned m = rnd() % (big ? MP3_SYNTH_MAX_QUANT + 1 : 16);
			max = m > max ? m : max;
			buf[vals + i] = (uint16_t)(m | (rnd() & 1 ? 0x8000u : 0));
		}
		if (mp3_synth_segment(p + MP3_SEG_WORDS * n, len, at, stride, (int)(rnd() % 260) - 47,
		            max) < 0)
			mp3_synth_segment(p + MP3_SEG_WORDS * n, len, at, stride, 200, max);
		vals += len;
		n++;
		at += stride * len;
	}
	memcpy(p + MP3_SEG_WORDS * n, buf, sizeof(buf[0]) * (size_t)vals);
	*values = (uint16_t)vals;
	*segs = (uint16_t)n;
	return MP3_SEG_WORDS * (size_t)n + (size_t)vals;
}

static size_t random_job(uint16_t *job, bool first, int force) {
	bool stereo = force ? force == 2 : rnd() & 1, dequant = rnd() % 3 != 0, big = rnd() % 4 == 0;
	int nch = stereo ? 2 : 1;
	size_t w = MP3_JOB_HEADER;

	job[MP3_JOB_FLAGS] = (uint16_t)((first ? MP3_JOB_RESET : 0) | (stereo ? MP3_JOB_STEREO : 0) |
	                                (dequant ? MP3_JOB_DEQUANT : 0) |
	                                (dequant && stereo && rnd() & 1 ? MP3_JOB_MS : 0));
	for (int c = 0; c < nch; c++) {
		unsigned block = rnd() & 3, mixed = block == 2 && rnd() & 1;
		int count = (int)(rnd() % (MP3_SYNTH_SAMPLES + 1));
		job[MP3_JOB_BLOCK0 + c] = (uint16_t)(block | mixed << 2);
		if (dequant) {
			w += quantized(job + w, count, big, &job[MP3_JOB_COUNT0 + c], &job[MP3_JOB_SEGS0 + c]);
		} else {
			job[MP3_JOB_COUNT0 + c] = (uint16_t)count;
			job[MP3_JOB_SEGS0 + c] = 0;
			w += coefficients(job + w, count, big);
		}
	}
	return w;
}

static bool wait_word(TeakraContext *t, uint16_t addr, uint16_t value, bool equal) {
	for (long cycles = 0; cycles < TIMEOUT; cycles += STEP) {
		if ((Teakra_DataRead(t, addr, true) == value) == equal)
			return true;
		Teakra_Run(t, STEP);
	}
	return false;
}

/* Direct output with nch channels: returns the number of bad blocks. */
static long direct(TeakraContext *t, int nch, long jobs) {
	static uint16_t job[MP3_JOB_MAX_WORDS];
	static int16_t pcm[2 * MP3_SYNTH_SAMPLES];
	static int16_t fifo[FIFO_WORDS];
	static struct mp3_synth model;
	unsigned level = 0, rd = 0, wr = 0, cur = 0x4000, target = 0x4000;
	uint16_t req = 0;
	long bad = 0, blocks = 0;
	bool first = true;

	mp3_synth_reset(&model);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_WR, 0, true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_WR + 1, 0, true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_WR + 2, (uint16_t)nch, true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_CUR, (uint16_t)cur, true);
	Teakra_DataWrite(t, GAIN, (uint16_t)target, true);
	Teakra_DataWrite(t, REQ, 0, true);
	Teakra_DataWrite(t, ACK, 0, true);
	for (long n = 0; n < jobs; n++) {
		bool silent = rnd() % 8 == 0;
		size_t words = random_job(job, first && !silent, nch);
		unsigned head = rnd() % 3 ? 0 : rnd() % MP3_SYNTH_SAMPLES;
		unsigned frames = rnd() % 3 ? MP3_SYNTH_SAMPLES - head : rnd() % (MP3_SYNTH_SAMPLES - head);
		unsigned count = frames * (unsigned)nch;

		if (level + count > FIFO_WORDS)
			count = (FIFO_WORDS - level) / (unsigned)nch * (unsigned)nch;
		if (silent) {
			memset(pcm, 0, sizeof(pcm));
			head = 0;
		} else {
			if (mp3_synth_run(&model, job, words, pcm) < 0)
				return 1;
			first = false;
			for (size_t i = 0; i < words; i++)
				Teakra_DataWrite(t, (uint16_t)(JOB_ADDR + i), job[i], true);
		}
		for (unsigned i = 0; i < count; i++) {
			fifo[wr] = pcm[head * (unsigned)nch + i];
			wr = (wr + 1) % FIFO_WORDS;
		}
		level += count;
		uint16_t done = Teakra_DataRead(t, DONE_ADDR, true);
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_FROM, (uint16_t)(head * (unsigned)nch), true);
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_FROM + 1, (uint16_t)count, true);
		Teakra_DataWrite(t, PENDING_ADDR, silent ? FW89_DSP_MP3_CORE_SILENCE : MAGIC, true);
		if (!wait_word(t, DONE_ADDR, done, false)) {
			printf("direct job %ld: no completion\n", n);
			return 1;
		}
		/* Blocks while the FIFO holds one, sometimes a short one at the end. */
		unsigned need = nch == 2 ? BLOCK : BLOCK / 2;
		while (level >= need || (level && rnd() % 16 == 0)) {
			unsigned take = level >= need ? need : level;
			if (rnd() % 4 == 0)
				target = rnd() % 0x4001;
			Teakra_DataWrite(t, GAIN, (uint16_t)target, true);
			Teakra_DataWrite(t, TAKE, (uint16_t)take, true);
			Teakra_DataWrite(t, REQ, ++req, true);
			if (!wait_word(t, ACK, req, true)) {
				printf("direct block %ld: no answer\n", blocks);
				return 1;
			}
			int step = ((int)target - (int)cur) / 512;
			if (!step)
				cur = target;
			unsigned out = 0;
			int wrong = -1;
			for (unsigned i = 0; i < take; i += (unsigned)nch) {
				for (int c = 0; c < 2; c++) {
					int16_t x = fifo[(rd + (nch == 2 ? (unsigned)c : 0)) % FIFO_WORDS];
					int16_t want = (int16_t)(((int32_t)x * (int32_t)cur) >> 14);
					int16_t got = (int16_t)Teakra_DataRead(t, (uint16_t)(PCMBUF + out), true);
					if (got != want && wrong < 0)
						wrong = (int)out;
					out++;
				}
				rd = (rd + (unsigned)nch) % FIFO_WORDS;
				cur = (unsigned)((int)cur + step);
			}
			for (; out < BLOCK; out++)
				if (Teakra_DataRead(t, (uint16_t)(PCMBUF + out), true) && wrong < 0)
					wrong = (int)out;
			if (Teakra_DataRead(t, FW89_DSP_MP3_CORE_CUR, true) != cur && wrong < 0)
				wrong = BLOCK;
			if (wrong >= 0 && bad++ < 5)
				printf("direct %d ch block %ld (take %u, gain %u): word %d\n", nch, blocks, take,
				        cur, wrong);
			level -= take;
			blocks++;
		}
	}
	printf("direct %d ch: %ld jobs, %ld blocks, %ld differ\n", nch, jobs, blocks, bad);
	return bad;
}

int main(int argc, char **argv) {
	/* mov 0x0001, st0 / loop: call WORKER / br loop */
	static const uint16_t scaffold[] = {0x5e08, 0x0001, 0x41c0, FW89_DSP_MP3_CORE_WORKER, 0x4180,
	        0x0002};
	static uint16_t job[MP3_JOB_MAX_WORDS];
	static int16_t want[2 * MP3_SYNTH_SAMPLES];
	static struct mp3_synth model;

	if (argc < 2) {
		fprintf(stderr, "usage: test_mp3_teakra CONTAINER [JOBS]\n");
		return 2;
	}
	long jobs = argc > 2 ? atol(argv[2]) : 300;
	TeakraContext *t = Teakra_Create();
	Teakra_Reset(t);
	if (load(t, argv[1])) {
		fprintf(stderr, "test_mp3_teakra: cannot load %s\n", argv[1]);
		return 2;
	}
	for (unsigned i = 0; i < sizeof(scaffold) / sizeof(scaffold[0]); i++)
		Teakra_ProgramWrite(t, i, scaffold[i]);
	Teakra_Run(t, 100);
	mp3_synth_reset(&model);

	long bad = 0, total = 0, worst = 0;
	for (long n = 0; n < jobs; n++) {
		size_t words = random_job(job, n == 0, 0);
		int samples = (job[MP3_JOB_FLAGS] & MP3_JOB_STEREO ? 2 : 1) * MP3_SYNTH_SAMPLES;
		if (mp3_synth_run(&model, job, words, want) < 0) {
			printf("job %ld: malformed\n", n);
			return 1;
		}
		for (size_t i = 0; i < words; i++)
			Teakra_DataWrite(t, (uint16_t)(JOB_ADDR + i), job[i], true);
		uint16_t done = Teakra_DataRead(t, DONE_ADDR, true);
		Teakra_DataWrite(t, PENDING_ADDR, MAGIC, true);
		long cycles = 0;
		while (Teakra_DataRead(t, DONE_ADDR, true) == done && cycles < TIMEOUT) {
			Teakra_Run(t, STEP);
			cycles += STEP;
		}
		if (cycles >= TIMEOUT || Teakra_DataRead(t, PENDING_ADDR, true)) {
			printf("job %ld: no completion\n", n);
			return 1;
		}
		total += cycles;
		worst = cycles > worst ? cycles : worst;
		for (int i = 0; i < samples; i++) {
			int16_t got = (int16_t)Teakra_DataRead(t, (uint16_t)(JOB_ADDR + i), true);
			if (got != want[i]) {
				if (bad++ < 5)
					printf("job %ld (flags %x blocks %x %x) sample %d: %d, model %d\n", n,
					        job[MP3_JOB_FLAGS], job[MP3_JOB_BLOCK0], job[MP3_JOB_BLOCK1], i, got,
					        want[i]);
				break;
			}
		}
	}
	printf("%ld jobs, %ld differ, about %ld instructions per job (worst %ld)\n", jobs, bad,
	        total / jobs, worst);
	long direct_bad = direct(t, 2, jobs / 2) + direct(t, 1, jobs / 2);
	Teakra_Destroy(t);
	return bad != 0 || direct_bad != 0;
}
