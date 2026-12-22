/* SPDX-License-Identifier: MIT */
/*
 * dsp/aac's program in Teakra against aac_synth_run() (doc/aac-dsp.md): random jobs of every
 * window sequence and shape, both input paths, patches, TNS both ways, mid/side and intensity
 * stereo, mono, resets and extreme values, then the jobs of real streams, must give the same
 * PCM, word for word. MP3's worker (dsp/mp3/core.asm) runs the jobs from a loop at P:0000 that
 * stands in for the stock idle loop; its direct output must append the right PCM words after a
 * job and in APPEND mode.
 *
 *   test_aac_teakra CONTAINER [JOBS [DUMP...]]   CONTAINER: dsp/aac/gen.py --container
 *                                                DUMP: pcmdec -A 0 -J (a word count, then the
 *                                                words, per job)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/aac_synth.h>
#include <teakra/teakra_c.h>

#include "dsp_aac_code.h"
#include "dsp_mp3_code.h"

#define JOB_ADDR     FW89_DSP_AAC_JOB
#define PENDING_ADDR FW89_DSP_MP3_CORE_PENDING
#define DONE_ADDR    FW89_DSP_MP3_CORE_DONE
#define FROM_ADDR    FW89_DSP_MP3_CORE_FROM
#define WR_ADDR      FW89_DSP_MP3_CORE_WR
#define STEP         50
#define TIMEOUT      20000000L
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

static void load_records(TeakraContext *t, const struct fw89_dsp_record *r, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		for (unsigned k = 0; k < r[i].words; k++)
			if (r[i].kind == 0)
				Teakra_ProgramWrite(t, (uint32_t)(r[i].address + k), r[i].data[k]);
			else
				Teakra_DataWrite(t, (uint16_t)(r[i].address + k), r[i].data[k], true);
}

/* Runs the worker until DONE moves: the cycles taken, -1 on a timeout. */
static long run_worker(TeakraContext *t, uint16_t pending) {
	uint16_t done = Teakra_DataRead(t, DONE_ADDR, true);
	Teakra_DataWrite(t, PENDING_ADDR, pending, true);
	long cycles = 0;
	while (Teakra_DataRead(t, DONE_ADDR, true) == done) {
		if (cycles >= TIMEOUT)
			return -1;
		Teakra_Run(t, STEP);
		cycles += STEP;
	}
	return Teakra_DataRead(t, PENDING_ADDR, true) ? -1 : cycles;
}

struct segments {
	uint16_t segs[3 * 64], vals[AAC_SYNTH_SAMPLES];
	int nseg, nval;
	size_t room;
	bool extreme;
};

/* A segment of random values: false when the job has no room for it. */
static bool segment(struct segments *g, int first, int windows, int len) {
	if (g->nseg == 64 || (size_t)(g->nval + windows * len + 3 * (g->nseg + 1) + 64) > g->room)
		return false;
	unsigned max = 0, top = g->extreme ? AAC_VALUE_MAX + 1 : rnd() % 4 ? 16 : 256;
	for (int i = 0; i < windows * len; i++) {
		unsigned m = rnd() % 3 ? rnd() % top : 0;
		max = m > max ? m : max;
		g->vals[g->nval + i] = (uint16_t)(m | (rnd() & 1 ? AAC_VALUE_SIGN : 0));
	}
	int gain = g->extreme ? 40 + (int)(rnd() % 120) : (int)(rnd() % 150) - 60;
	while (aac_synth_segment(g->segs + 3 * g->nseg, first, windows, len, gain, max) < 0)
		gain = gain < AAC_SYNTH_GAIN_MIN ? AAC_SYNTH_GAIN_MIN : gain - 7;
	g->nval += windows * len;
	g->nseg++;
	return true;
}

/* One channel's segments, values, patches and TNS filters. */
static size_t dequant_channel(uint16_t *job, int ch, uint16_t *p, size_t room, bool extreme) {
	static struct segments g;

	g.nseg = g.nval = 0;
	g.room = room;
	g.extreme = extreme;
	if ((job[AAC_JOB_WIN0 + ch] & 3) == 2) {
		/* groups of short windows, a band's values window after window */
		for (int w = 0, more = 1; w < 8 && more; ) {
			int windows = 1 + (int)(rnd() % (unsigned)(8 - w)), end = (int)(rnd() % 129);
			for (int at = 0; at < end && more; ) {
				int len = 1 + (int)(rnd() % 32);
				len = len > end - at ? end - at : len;
				more = segment(&g, 128 * w + at, windows, len);
				at += len + (rnd() % 8 == 0 ? (int)(rnd() % 8) : 0);
			}
			w += windows;
		}
	} else {
		int end = (int)(rnd() % (AAC_SYNTH_SAMPLES + 1));
		for (int at = (int)(rnd() % 4), more = 1; at < end && more; ) {
			int len = 1 + (int)(rnd() % 48);
			len = len > end - at ? end - at : len;
			more = segment(&g, at, 1, len);
			at += len + (rnd() % 8 == 0 ? (int)(rnd() % 40) : 0);
		}
	}
	uint16_t *segs = g.segs, *vals = g.vals;
	int nseg = g.nseg, nval = g.nval;
	size_t w = 0;
	memcpy(p, segs, 3 * sizeof(uint16_t) * (size_t)nseg);
	w += 3 * (size_t)nseg;
	memcpy(p + w, vals, sizeof(uint16_t) * (size_t)nval);
	w += (size_t)nval;
	job[AAC_JOB_COUNT0 + ch] = (uint16_t)nval;
	job[AAC_JOB_SEGS0 + ch] = (uint16_t)nseg;

	int patches = rnd() % 4 == 0 ? (int)(rnd() % 4) : 0;
	for (int i = 0; i < patches; i++, w += AAC_PATCH_WORDS) {
		int32_t v = aac_synth_big(256 + rnd() % 8000, (int)(rnd() % 60), rnd() & 1);
		p[w] = (uint16_t)(rnd() % AAC_SYNTH_SAMPLES);
		p[w + 1] = (uint16_t)v;
		p[w + 2] = (uint16_t)((uint32_t)v >> 16);
	}
	job[AAC_JOB_PATCH0 + ch] = (uint16_t)patches;

	size_t tns = 0;
	int filters = rnd() % 3 == 0 ? 1 + (int)(rnd() % 3) : 0;
	for (int f = 0; f < filters && w + tns + 4 + AAC_TNS_MAX_ORDER <= room; f++) {
		int order = 1 + (int)(rnd() % AAC_TNS_MAX_ORDER), lpc[AAC_TNS_MAX_ORDER];
		int start = (int)(rnd() % AAC_SYNTH_SAMPLES);
		int len = 1 + (int)(rnd() % (unsigned)(AAC_SYNTH_SAMPLES - start));
		for (int j = 0; j < order; j++) {
			int range = extreme ? 1 << 24 : 1 << 19;
			lpc[j] = (int)(rnd() % (unsigned)(2 * range)) - range;
		}
		tns += aac_synth_tns(p + w + tns, start, len, rnd() & 1, order, lpc);
	}
	w += tns;
	job[AAC_JOB_TNS0 + ch] = (uint16_t)tns;
	return w;
}

static size_t coefficient_channel(uint16_t *job, int ch, uint16_t *p, size_t room, bool extreme) {
	unsigned count = rnd() % (AAC_SYNTH_SAMPLES + 1), segs;
	while ((segs = (count + 15) / 16) + count > room)
		count /= 2;
	for (unsigned i = 0; i < segs; i++)
		p[i] = (uint16_t)(extreme ? 16 - rnd() % 3 : rnd() % 17);
	for (unsigned i = 0; i < count; i++)
		p[segs + i] = (uint16_t)(extreme ? (rnd() & 1 ? 0x7fff : 0x8000) : rnd());
	job[AAC_JOB_COUNT0 + ch] = (uint16_t)count;
	job[AAC_JOB_SEGS0 + ch] = (uint16_t)segs;
	job[AAC_JOB_PATCH0 + ch] = 0;
	job[AAC_JOB_TNS0 + ch] = 0;
	return segs + count;
}

static size_t random_job(uint16_t *job, bool reset, int force_nch, int force_seq) {
	bool stereo = force_nch ? force_nch == 2 : rnd() % 3 != 0;
	bool dequant = rnd() % 5 != 0, extreme = rnd() % 10 == 0;
	int nch = stereo ? 2 : 1;

	memset(job, 0, AAC_JOB_HEADER * sizeof(*job));
	job[AAC_JOB_FLAGS] = (uint16_t)((reset ? AAC_JOB_RESET : 0) | (stereo ? AAC_JOB_STEREO : 0) |
	                                (dequant ? AAC_JOB_DEQUANT : 0));
	size_t w = AAC_JOB_HEADER;
	for (int c = 0; c < nch; c++) {
		int seq = force_seq >= 0 ? force_seq : (int)(rnd() % 4);
		job[AAC_JOB_WIN0 + c] = (uint16_t)(seq | (rnd() & 1) << 2 | (rnd() & 1) << 3);
		size_t room = (AAC_JOB_MAX_WORDS - w - 64) / (size_t)(nch - c);
		w += dequant ? dequant_channel(job, c, job + w, room, extreme)
		             : coefficient_channel(job, c, job + w, room, extreme);
	}
	if (stereo) {
		int bands = rnd() % 3 ? (int)(rnd() % 12) : 0;
		for (int b = 0; b < bands && w + AAC_ST_WORDS <= AAC_JOB_MAX_WORDS; b++) {
			uint16_t *s = job + w;
			int first = (int)(rnd() % 1000), len = 1 + (int)(rnd() % 64), windows = 1;
			if (rnd() & 1) {
				windows = 1 + (int)(rnd() % 8);
				first = (int)(rnd() % (unsigned)(9 - windows)) * 128 + (int)(rnd() % 100);
				if (first % 128 + len > 128)
					len = 128 - first % 128;
			} else if (first + len > AAC_SYNTH_SAMPLES) {
				len = AAC_SYNTH_SAMPLES - first;
			}
			s[0] = (uint16_t)(first | (windows - 1) << AAC_SEG_WINDOWS_SHIFT);
			s[1] = (uint16_t)len;
			if (rnd() & 1) {
				s[2] = s[3] = 0;
			} else {
				aac_synth_intensity((int)(rnd() % 300) - 100, rnd() & 1, &s[2], &s[3]);
			}
			w += AAC_ST_WORDS;
			job[AAC_JOB_STEREO_BANDS]++;
		}
	}
	return w;
}

struct stats {
	long jobs, bad, cycles, worst;
};

/* Runs one job on both sides and compares: 0, or 1 if the PCM differs, -1 if either fails. */
static int compare(TeakraContext *t, struct aac_synth *model, const uint16_t *job, size_t words,
        struct stats *st, const char *what) {
	static int16_t want[2 * AAC_SYNTH_SAMPLES];
	int samples = (job[AAC_JOB_FLAGS] & AAC_JOB_STEREO ? 2 : 1) * AAC_SYNTH_SAMPLES;

	if (aac_synth_run(model, job, words, want) < 0) {
		printf("%s job %ld: malformed\n", what, st->jobs);
		return -1;
	}
	for (size_t i = 0; i < words; i++)
		Teakra_DataWrite(t, (uint16_t)(JOB_ADDR + i), job[i], true);
	Teakra_DataWrite(t, FROM_ADDR, 0, true);
	Teakra_DataWrite(t, FROM_ADDR + 1, 0, true);
	long cycles = run_worker(t, FW89_DSP_AAC_MAGIC);
	if (cycles < 0) {
		printf("%s job %ld: no completion\n", what, st->jobs);
		return -1;
	}
	st->jobs++;
	st->cycles += cycles;
	st->worst = cycles > st->worst ? cycles : st->worst;
	for (int i = 0; i < samples; i++) {
		int16_t got = (int16_t)Teakra_DataRead(t, (uint16_t)(JOB_ADDR + i), true);
		if (got != want[i]) {
			if (st->bad++ < 8)
				printf("%s job %ld (flags %x win %x %x) sample %d: %d, model %d\n", what,
				        st->jobs - 1, job[AAC_JOB_FLAGS], job[AAC_JOB_WIN0],
				        job[AAC_JOB_WIN0 + 1], i, got, want[i]);
			return 1;
		}
	}
	return 0;
}

/* Cycles of one kind of job, after a warm-up job of the same kind. */
static void measure(TeakraContext *t, const char *name, int nch, int seq, bool dequant) {
	static uint16_t job[AAC_JOB_MAX_WORDS];
	static struct aac_synth model;
	struct stats st = {0};

	aac_synth_reset(&model);
	for (int n = 0; n < 8; n++) {
		size_t words;
		do {
			words = random_job(job, n == 0, nch, seq);
		} while ((job[AAC_JOB_FLAGS] & AAC_JOB_DEQUANT ? 1 : 0) != dequant);
		if (compare(t, &model, job, words, &st, name))
			return;
	}
	printf("cycles %-26s %ld (worst %ld)\n", name, st.cycles / st.jobs, st.worst);
}

static long dump_file(TeakraContext *t, const char *path, struct stats *st) {
	static uint16_t job[AAC_JOB_MAX_WORDS];
	static struct aac_synth model;
	FILE *f = fopen(path, "rb");
	uint16_t n;
	long bad = 0;

	if (!f) {
		printf("%s: cannot open\n", path);
		return 1;
	}
	aac_synth_reset(&model);
	while (fread(&n, 2, 1, f) == 1) {
		if (n > AAC_JOB_MAX_WORDS || fread(job, 2, n, f) != n) {
			printf("%s: truncated\n", path);
			bad++;
			break;
		}
		if (job[AAC_JOB_FLAGS] & AAC_JOB_RESET)
			aac_synth_reset(&model);
		int r = compare(t, &model, job, n, st, path);
		if (r < 0) {
			bad++;
			break;
		}
		bad += r;
	}
	fclose(f);
	return bad;
}

/* The worker's direct output after jobs and in APPEND mode: returns the number of mistakes. */
static long direct(TeakraContext *t, long jobs) {
	static uint16_t job[AAC_JOB_MAX_WORDS];
	static int16_t pcm[2 * AAC_SYNTH_SAMPLES];
	static struct aac_synth model;
	long bad = 0;

	aac_synth_reset(&model);
	for (long n = 0; n < jobs; n++) {
		size_t words = random_job(job, n == 0, 0, -1);
		unsigned nch = job[AAC_JOB_FLAGS] & AAC_JOB_STEREO ? 2 : 1;
		if (aac_synth_run(&model, job, words, pcm) < 0)
			return 1;
		for (size_t i = 0; i < words; i++)
			Teakra_DataWrite(t, (uint16_t)(JOB_ADDR + i), job[i], true);
		/* the first half with the job, the second half in APPEND mode */
		for (int half = 0; half < 2; half++) {
			unsigned from = half ? 512 * nch : rnd() % 64 * nch;
			unsigned count = half ? 512 * nch : 512 * nch - from;
			unsigned wr = Teakra_DataRead(t, WR_ADDR, true);
			Teakra_DataWrite(t, FROM_ADDR, (uint16_t)from, true);
			Teakra_DataWrite(t, FROM_ADDR + 1, (uint16_t)count, true);
			if (run_worker(t, half ? FW89_DSP_MP3_CORE_APPEND : FW89_DSP_AAC_MAGIC) < 0) {
				printf("direct job %ld: no completion\n", n);
				return bad + 1;
			}
			for (unsigned i = 0; i < count; i++) {
				unsigned q = (wr + i) % FIFO_WORDS;
				uint16_t at = (uint16_t)(q < FW89_DSP_MP3_CORE_FIFO_A_WORDS
				                                 ? FW89_DSP_MP3_CORE_FIFO_A + q
				                                 : FW89_DSP_MP3_CORE_FIFO_B + q -
				                                           FW89_DSP_MP3_CORE_FIFO_A_WORDS);
				if ((int16_t)Teakra_DataRead(t, at, true) != pcm[from + i]) {
					if (bad++ < 5)
						printf("direct job %ld half %d: word %u\n", n, half, i);
					break;
				}
			}
			/* the ARM's reader keeps up: the FIFO never overflows */
			Teakra_DataWrite(t, FW89_DSP_MP3_CORE_WR + 1, Teakra_DataRead(t, WR_ADDR, true), true);
		}
	}
	printf("direct: %ld jobs, %ld differ\n", jobs, bad);
	return bad;
}

int main(int argc, char **argv) {
	/* mov 0x0001, st0 / loop: call WORKER / br loop */
	static const uint16_t scaffold[] = {0x5e08, 0x0001, 0x41c0, FW89_DSP_MP3_CORE_WORKER, 0x4180,
	        0x0002};
	static uint16_t job[AAC_JOB_MAX_WORDS];
	static struct aac_synth model;

	if (argc < 2) {
		fprintf(stderr, "usage: test_aac_teakra CONTAINER [JOBS [DUMP...]]\n");
		return 2;
	}
	long jobs = argc > 2 ? atol(argv[2]) : 300;
	TeakraContext *t = Teakra_Create();
	Teakra_Reset(t);
	load_records(t, fw89_dsp_mp3_core_records, FW89_DSP_MP3_CORE_RECORDS);
	if (load(t, argv[1])) {
		fprintf(stderr, "test_aac_teakra: cannot load %s\n", argv[1]);
		return 2;
	}
	for (unsigned i = 0; i < sizeof(scaffold) / sizeof(scaffold[0]); i++)
		Teakra_ProgramWrite(t, i, scaffold[i]);
	Teakra_Run(t, 100);

	struct stats st = {0};
	long bad = 0;
	aac_synth_reset(&model);
	for (long n = 0; n < jobs; n++) {
		size_t words = random_job(job, n == 0 || rnd() % 16 == 0, 0, -1);
		int r = compare(t, &model, job, words, &st, "random");
		if (r < 0)
			return 1;
		bad += r;
	}
	printf("random: %ld jobs, %ld differ, %ld cycles per job (worst %ld)\n", st.jobs, bad,
	        st.cycles / (st.jobs ? st.jobs : 1), st.worst);
	for (int i = 3; i < argc; i++) {
		struct stats ds = {0};
		long b = dump_file(t, argv[i], &ds);
		printf("%s: %ld jobs, %ld differ, %ld cycles per job (worst %ld)\n", argv[i], ds.jobs, b,
		        ds.cycles / (ds.jobs ? ds.jobs : 1), ds.worst);
		bad += b + !ds.jobs;
	}
	measure(t, "stereo long (dequant)", 2, 0, true);
	measure(t, "stereo short (dequant)", 2, 2, true);
	measure(t, "mono long (dequant)", 1, 0, true);
	measure(t, "stereo long (coefficients)", 2, 0, false);
	bad += direct(t, jobs / 4 + 1);
	Teakra_Destroy(t);
	return bad != 0;
}
