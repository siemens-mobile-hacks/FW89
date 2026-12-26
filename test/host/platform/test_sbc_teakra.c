/* SPDX-License-Identifier: MIT */
/* Compare internal subbands before quantization, then encode the DSP result
 * with the reference bit allocator and compare every byte including CRC. */
#include <stdio.h>
#include <audiod/mp3_synth.h>
#include <audiod/aac_synth.h>
#include "dsp_mp3_code.h"
#include "dsp_aac_code.h"
#include "dsp_sbc_code.h"
#include "dsp_codec_code.h"
#include <stdlib.h>
#include <teakra/teakra_c.h>

/* The reference analysis and packing functions have internal linkage. */
#include "sbc_encoder.c"

enum { OUTPUT = 0xd380, DONE = 0x354, HISTORY = 72, SAMPLES = 128 };

static void boot(TeakraContext *t, const uint16_t *program) {
	Teakra_Reset(t);
	for (unsigned n = 0; n < 4; n++) {
		for (unsigned i = 0; i < program[2]; i++) {
			if (program[0])
				Teakra_DataWrite(t, program[1] + i, program[3 + i], true);
			else
				Teakra_ProgramWrite(t, program[1] + i, program[3 + i]);
		}
		program += 3 + program[2];
	}
	Teakra_DataWrite(t, DONE, 0, true);
}

static int command(TeakraContext *t, unsigned op) {
	Teakra_DataWrite(t, DONE, op, true);
	int step = op == 2 ? 1000 : 10;
	for (int i = step; i <= (op == 2 ? 5000000 : op == 4 ? 100000 : 20000); i += step) {
		Teakra_Run(t, step);
		if (!Teakra_DataRead(t, DONE, true))
			return i;
	}
	return -1;
}

static int run(TeakraContext *t, int16_t input[2][200], int16_t out[2][128],
               uint16_t first, uint16_t second) {
	for (unsigned c = 0; c < 2; c++) {
		uint16_t base = OUTPUT + 128 * c, tail = 0xf4a0 + HISTORY * c;
		uint16_t params[] = {first + c, base + 72, tail, base, base,
		                     second + c, base + 136, base + 128, tail, base + 64};
		for (unsigned i = 0; i < 10; i++)
			Teakra_DataWrite(t, 0x340 + c * 10 + i, params[i], true);
		for (unsigned i = 0; i < HISTORY; i++)
			Teakra_DataWrite(t, tail + i, input[c][i], true);
		for (unsigned i = 0; i < SAMPLES; i++) {
			unsigned address = (i < 64 ? first : second) + 2 * (i % 64) + c;
			Teakra_DataWrite(t, address, input[c][HISTORY + i], true);
		}
	}
	int steps = command(t, 1);
	for (unsigned c = 0; c < 2; c++) {
		for (unsigned i = 0; i < HISTORY; i++)
			if ((int16_t)Teakra_DataRead(t, 0xf4a0 + HISTORY * c + i, true) != input[c][SAMPLES + i])
				return -1;
		for (unsigned i = 0; i < SAMPLES; i++)
			out[c][i] = (int16_t)Teakra_DataRead(t, OUTPUT + SAMPLES * c + i, true);
	}
	return steps;
}

static int16_t alignas(sizeof(int)) bands[2][SBC_MAX_SAMPLES];
static bool use_dsp;

bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history,
                     int16_t *out, unsigned *cookie) {
	(void)history;
	(void)cookie;
	(void)pcm;
	if (use_dsp)
		memcpy(out, bands, sizeof(bands));
	return use_dsp;
}

static void load_records(TeakraContext *t, const struct fw89_dsp_record *r, unsigned count) {
	for (; count; count--, r++)
		for (unsigned i = 0; i < r->words; i++) {
			if (r->kind)
				Teakra_DataWrite(t, r->address + i, r->data[i], true);
			else
				Teakra_ProgramWrite(t, r->address + i, r->data[i]);
		}
}

static void read_block(TeakraContext *t, unsigned frame, int16_t out[2][SAMPLES]) {
	unsigned at = frame ? FW89_DSP_SBC_BLOCK_PCMBUF : FW89_DSP_SBC_BLOCK_FIRST;
	for (unsigned i = 0; i < 2 * SAMPLES; i++)
		out[i / SAMPLES][i % SAMPLES] = (int16_t)Teakra_DataRead(t, at + i, true);
}

/* block.asm on full-scale and random samples, one or two frames a call, its history kept. */
static int compare_block(TeakraContext *t, const uint16_t *program) {
	const struct sbc_frame f = {.freq = SBC_FREQ_44K1, .mode = SBC_MODE_STEREO, .nblocks = 16,
	        .nsubbands = 8, .bitpool = 47, .bam = SBC_BAM_LOUDNESS};
	struct sbc_estate filters[2] = {0};
	unsigned seed = 321;
	int max_steps = 0;
	boot(t, program);
	load_records(t, fw89_dsp_sbc_block_records, FW89_DSP_SBC_BLOCK_RECORDS);
	for (unsigned call = 0; call < 96; call++) {
		unsigned frames = call % 5 == 3 ? 1 : 2;
		int16_t want[2][2][SAMPLES], got[2][SAMPLES];
		for (unsigned n = 0; n < frames; n++) {
			int16_t pcm[2 * SAMPLES];
			for (unsigned i = 0; i < 2 * SAMPLES; i++) {
				seed = 1664525u * seed + 1013904223u;
				/* The window's signs give the largest sums. */
				bool sign = (i / 2 / 8 + (i & 1)) & 1;
				pcm[i] = call < 4 ? (sign ? INT16_MIN : INT16_MAX) : call < 6 ? INT16_MIN :
				        call < 8 ? INT16_MAX : call < 12 ? (seed >> 31 ? INT16_MIN : INT16_MAX) :
				        (int16_t)(seed >> 16);
				Teakra_DataWrite(t, FW89_DSP_SBC_BLOCK_PCMBUF + 2 * SAMPLES * n + i, pcm[i], true);
			}
			for (unsigned c = 0; c < 2; c++)
				analyze(filters + c, &f, pcm + c, 2, want[n][c]);
		}
		Teakra_DataWrite(t, DONE + 1, 4 * frames, true);
		int steps = command(t, 4);
		if (steps > max_steps)
			max_steps = steps;
		for (unsigned n = 0; n < frames; n++) {
			read_block(t, n, got);
			if (steps < 0 || memcmp(got, want[n], sizeof(got))) {
				fprintf(stderr, "block call %u frame %u differs or timed out\n", call, n);
				return 1;
			}
		}
	}
	printf("PASS block analysis, up to %d steps for two stereo frames\n", max_steps);
	return 0;
}

static int compare(TeakraContext *t, const uint16_t *program) {
	struct sbc_estate history[2] = {0};
	sbc_t codec;
	sbc_reset(&codec);
	int16_t pcm[2][HISTORY + SAMPLES] = {0};
	struct bt_sbc encoder = {0}, mixed = {0};
	int16_t interleaved[256];
	struct sbc_frame f = {.nblocks = 16, .nsubbands = 8, .bam = SBC_BAM_LOUDNESS};
	unsigned seed = 123, max_steps = 0;
	const unsigned pools[] = {2, 35, 47, 53};
	for (unsigned frame = 0; frame < 128; frame++) {
		f.mode = frame & 1 ? SBC_MODE_JOINT_STEREO : SBC_MODE_STEREO;
		f.freq = frame & 2 ? SBC_FREQ_44K1 : SBC_FREQ_48K;
		f.bitpool = pools[frame / 4 % 4];
		int16_t expected[2][SAMPLES];
		for (unsigned c = 0; c < 2; c++) {
			memmove(pcm[c], pcm[c] + SAMPLES, HISTORY * sizeof(int16_t));
			int16_t *src = pcm[c] + HISTORY;
			for (unsigned i = 0; i < SAMPLES; i++) {
				seed = 1664525u * seed + 1013904223u;
				src[i] = frame == 0 ? 0 : frame == 1 ? (i == c ? INT16_MAX : 0) :
				         frame == 2 ? INT16_MIN : frame == 3 ? INT16_MAX :
				         frame == 4 ? (i & 1 ? INT16_MIN : INT16_MAX) : (int16_t)(seed >> 16);
			}
			for (unsigned i = 0; i < SAMPLES; i++)
				interleaved[i * 2 + c] = src[i];
			analyze(history + c, &f, src, 1, expected[c]);
		}
		/* The speaker FIFO is idle during Bluetooth output. Model holding
		 * the last 64 stereo pairs of a 576-pair MP3 granule in FIFO_B
		 * while the following granule overwrites JOB (dsp/mp3/layout.inc).
		 * Also cover every frame offset in a 1024-pair AAC job. */
		enum { JOB = 0x6820, FIFO_B = 0x7140, STAGING = 0xd458 };
		unsigned mp3 = frame * SAMPLES % 576, aac = frame * SAMPLES % 1024;
		uint16_t sources[][2] = {
		        {STAGING, STAGING + 128},
		        {JOB + 2 * aac, JOB + 2 * aac + 128},
		        {mp3 == 512 ? FIFO_B : JOB + 2 * mp3, JOB + 2 * ((mp3 + 64) % 576)}};
		for (unsigned layout = 0; layout < sizeof(sources) / sizeof(sources[0]); layout++) {
			boot(t, program);
			int steps = run(t, pcm, bands, sources[layout][0], sources[layout][1]);
			if (steps < 0 || memcmp(expected, bands, sizeof(expected))) {
				fprintf(stderr, "frame %u source %u differs or timed out\n", frame, layout);
				return 1;
			}
			if ((unsigned)steps > max_steps)
				max_steps = steps;
		}
		uint8_t reference[256], actual[256];
		unsigned bytes = sbc_get_frame_size(&f);
		use_dsp = true;
		if (bt_sbc_encode(&encoder, interleaved, &f, actual, bytes))
			return 1;
		if (sbc_encode(&codec, pcm[0] + HISTORY, 1, pcm[1] + HISTORY, 1,
		               &f, reference, sizeof(reference)) ||
		    memcmp(reference, actual, sbc_get_frame_size(&f))) {
			fprintf(stderr, "encoded frame %u differs\n", frame);
			return 1;
		}
		use_dsp = frame % 5 < 3;
		if (bt_sbc_encode(&mixed, interleaved, &f, actual, bytes) || memcmp(reference, actual, bytes)) {
			fprintf(stderr, "fallback frame %u differs\n", frame);
			return 1;
		}
	}
	printf("PASS 128 stereo frames, 32768 subband values, up to %u steps per stereo frame\n", max_steps);
	return 0;
}

/* Synthesis, FIFO, block request and analysis in a single DSP instance, as headset playback runs
 * them. Only the reference encoder consumes host PCM. */
static int chain(TeakraContext *t, const uint16_t *program, FILE *aac) {
	static struct mp3_synth mp3_model;
	static struct aac_synth aac_model;
	static uint16_t job[MP3_JOB_MAX_WORDS + AAC_JOB_MAX_WORDS];
	int16_t pcm[2 * (AAC_SYNTH_SAMPLES + 64)] = {0};
	const struct sbc_frame f = {.freq = SBC_FREQ_44K1, .mode = SBC_MODE_JOINT_STEREO,
	        .nblocks = 16, .nsubbands = 8, .bitpool = 47, .bam = SBC_BAM_LOUDNESS};
	struct bt_sbc encoder = {0};
	sbc_t reference;
	sbc_reset(&reference);
	boot(t, program);
	load_records(t, fw89_dsp_mp3_core_records, FW89_DSP_MP3_CORE_RECORDS);
	if (aac) {
		load_records(t, fw89_dsp_aac_synth_records, FW89_DSP_AAC_SYNTH_RECORDS);
		load_records(t, fw89_dsp_aac_tables_records, FW89_DSP_AAC_TABLES_RECORDS);
		aac_synth_reset(&aac_model);
	} else {
		load_records(t, fw89_dsp_mp3_synth_records, FW89_DSP_MP3_SYNTH_RECORDS);
		load_records(t, fw89_dsp_mp3_tables_records, FW89_DSP_MP3_TABLES_RECORDS);
		mp3_synth_reset(&mp3_model);
	}
	load_records(t, fw89_dsp_sbc_block_records, FW89_DSP_SBC_BLOCK_RECORDS);
	const uint16_t fifo[] = {0, 0, 2, 0x4000};
	for (unsigned i = 0; i < 4; i++)
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_WR + i, fifo[i], true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_GAIN, 0x4000, true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_REQ, 0, true);
	Teakra_DataWrite(t, FW89_DSP_MP3_CORE_ACK, 0, true);
	uint16_t request = 0;
	unsigned carry = 0, frames = 0, seed = 37;
	bool signal[2] = {false};
	struct sbc_estate filters[2] = {0};
	use_dsp = true;
	for (unsigned j = 0; j < 12; j++) {
		uint16_t words;
		if (aac) {
			do {
				if (fread(&words, 2, 1, aac) != 1 || words > AAC_JOB_MAX_WORDS ||
				    fread(job, 2, words, aac) != words)
					return 1;
			} while (!(job[AAC_JOB_FLAGS] & AAC_JOB_STEREO));
			if (!j)
				job[AAC_JOB_FLAGS] |= AAC_JOB_RESET;
			if (aac_synth_run(&aac_model, job, words, pcm) < 0)
				return 1;
		} else {
			memset(job, 0, MP3_JOB_HEADER * sizeof(*job));
			job[MP3_JOB_FLAGS] = MP3_JOB_STEREO | (j ? 0 : MP3_JOB_RESET);
			words = MP3_JOB_HEADER;
			for (unsigned c = 0; c < 2; c++) {
				job[MP3_JOB_COUNT0 + c] = 256;
				for (unsigned i = 0; i < 256; i++) {
					seed = seed * 1664525u + 1013904223u;
					int32_t v = (int32_t)seed >> 12;
					job[words++] = v;
					job[words++] = (uint32_t)v >> 16;
				}
			}
			if (mp3_synth_run(&mp3_model, job, words, pcm + 2 * carry) < 0)
				return 1;
		}
		const uint16_t base = FW89_DSP_MP3_CORE_JOB;
		for (unsigned i = 0; i < words; i++)
			Teakra_DataWrite(t, base + i, job[i], true);
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_FROM, 0, true);
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_FROM + 1,
		        2 * (aac ? AAC_SYNTH_SAMPLES : MP3_SYNTH_SAMPLES), true);
		Teakra_DataWrite(t, FW89_DSP_MP3_CORE_PENDING, FW89_DSP_MP3_CORE_MAGIC, true);
		if (command(t, 2) < 0 || Teakra_DataRead(t, FW89_DSP_MP3_CORE_PENDING, true))
			return 1;
		unsigned pairs = carry + (aac ? AAC_SYNTH_SAMPLES : MP3_SYNTH_SAMPLES);
		for (unsigned i = 0; i + SAMPLES <= pairs; i += SAMPLES) {
			unsigned slot = i / SAMPLES % 2;
			uint8_t want[256], actual[256];
			unsigned bytes = sbc_get_frame_size(&f);
			if (!slot) {
				unsigned n = i + 2 * SAMPLES <= pairs ? 2 : 1;
				Teakra_DataWrite(t, FW89_DSP_MP3_CORE_EQ_COUNT, 4 * n, true);
				Teakra_DataWrite(t, FW89_DSP_MP3_CORE_TAKE, 2 * SAMPLES * n, true);
				Teakra_DataWrite(t, FW89_DSP_MP3_CORE_REQ, ++request, true);
				if (command(t, 2) < 0 || Teakra_DataRead(t, FW89_DSP_MP3_CORE_ACK, true) != request)
					return 1;
			}
			read_block(t, slot, bands);
			for (unsigned c = 0; c < 2; c++) {
				int16_t expected[SAMPLES];
				analyze(filters + c, &f, pcm + 2 * i + c, 2, expected);
				if (memcmp(expected, bands[c], sizeof(expected))) {
					fprintf(stderr, "%s job %u frame %u channel %u subbands differ\n",
					        aac ? "AAC" : "MP3", j, frames, c);
					return 1;
				}
				for (unsigned k = 0; k < SAMPLES; k++)
					signal[c] |= expected[k] != 0;
			}
			if (sbc_encode(&reference, pcm + 2 * i, 2, pcm + 2 * i + 1, 2, &f, want, bytes) ||
			    bt_sbc_encode(&encoder, pcm + 2 * i, &f, actual, bytes) ||
			    memcmp(want, actual, bytes)) {
				fprintf(stderr, "%s job %u frame %u differs\n", aac ? "AAC" : "MP3", j, frames);
				return 1;
			}
			frames++;
		}
		carry = pairs % SAMPLES;
		memmove(pcm, pcm + 2 * (pairs - carry), 2 * carry * sizeof(*pcm));
	}
	if (!signal[0] || !signal[1] || carry || frames != (aac ? 96u : 54u)) {
		fprintf(stderr, "Missing channel or incomplete SBC output\n");
		return 1;
	}
	printf("PASS %s synthesis to %u SBC frames without PCM readback\n", aac ? "AAC" : "MP3", frames);
	return 0;
}

/* Exercise both channels, clipping, and feedback across consecutive blocks. */
static int check_eq(TeakraContext *t) {
	Teakra_Reset(t);
	load_records(t, fw89_dsp_mp3_eq_records, FW89_DSP_MP3_EQ_RECORDS);
	/* Configure fractional mode, call two passes, post completion and loop. */
	const uint16_t stub[] = {0x5e08, 1, 0x5e18, 2, 0x41c0, FW89_DSP_MP3_CORE_EQ_CODE,
	        0x5e18, 1, 0xd4bc, DONE, 0x4180, 0};
	for (unsigned i = 0; i < sizeof(stub) / sizeof(*stub); i++)
		Teakra_ProgramWrite(t, i, stub[i]);
	const int16_t taps[] = {12345, -3123, 1200, 2400, -1200};
	int state[2][5] = {0};
	for (unsigned c = 0; c < 2; c++) {
		unsigned row = FW89_DSP_MP3_CORE_EQ_COEFF + 6 * c;
		Teakra_DataWrite(t, row, 0xd6db + c, true);
		for (unsigned j = 0; j < 5; j++) {
			Teakra_DataWrite(t, row + j + 1, taps[j], true);
			Teakra_DataWrite(t, FW89_DSP_MP3_CORE_EQ_STATE + 5 * c + j, 0, true);
		}
	}
	for (unsigned block = 0; block < 2; block++) {
		int16_t expected[640];
		for (unsigned i = 0; i < 640; i++) {
			int x = (int16_t)((block * 640 + i) * 5371 + 123);
			Teakra_DataWrite(t, 0xd6db + i, x, true);
			int *s = state[i % 2];
			int sum = s[0] + x * taps[0];
			for (unsigned j = 1; j < 5; j++)
				sum += s[j] * taps[j];
			if (sum < -268435456)
				sum = -268435456;
			if (sum > 268435455)
				sum = 268435455;
			s[0] = sum & 8191;
			s[2] = s[1];
			s[1] = x;
			s[4] = s[3];
			expected[i] = s[3] = sum >> 13;
		}
		Teakra_DataWrite(t, DONE, 0, true);
		for (unsigned steps = 0; steps < 100000 && !Teakra_DataRead(t, DONE, true); steps++)
			Teakra_Run(t, 1);
		if (!Teakra_DataRead(t, DONE, true))
			return 1;
		for (unsigned i = 0; i < 10; i++)
			if ((int16_t)Teakra_DataRead(t, FW89_DSP_MP3_CORE_EQ_STATE + i, true) !=
			        state[i / 5][i % 5])
				return 1;
		for (unsigned i = 0; i < 640; i++) {
			int y = (int16_t)Teakra_DataRead(t, 0xd6db + i, true);
			if (y != expected[i]) {
				fprintf(stderr, "EQ block %u sample %u got %d expected %d\n", block, i, y, expected[i]);
				return 1;
			}
		}
	}
	return 0;
}

static int check_filter(TeakraContext *t, const uint16_t *program) {
	boot(t, program);
	load_records(t, fw89_dsp_codec_records, FW89_DSP_CODEC_RECORDS);
	unsigned seed = 123;
	for (unsigned trial = 0; trial < 64; trial++) {
		unsigned taps = trial % 2 ? 32 : 20, shift = taps == 32 ? 14 : 15;
		unsigned history = taps + 8 + trial * 3, n = taps == 32 ? 65 : 40;
		int16_t data[384], coeff[32];
		for (unsigned i = 0; i < taps; i++) {
			coeff[i] = (int16_t)rand_r(&seed) / 4;
			Teakra_DataWrite(t, OUTPUT + i, coeff[i], true);
		}
		for (unsigned i = 0; i < history; i++) {
			data[i] = (int16_t)rand_r(&seed);
			Teakra_DataWrite(t, OUTPUT + taps + i, data[i], true);
		}
		uint16_t params[] = {taps, OUTPUT + taps + history, n - 1, OUTPUT + taps};
		for (unsigned i = 0; i < 4; i++)
			Teakra_DataWrite(t, 0x340 + i, params[i], true);
		if (command(t, 5) < 0)
			return 1;
		for (unsigned i = 0; i < n; i++) {
			int64_t sum = 1 << (shift - 1);
			for (unsigned j = 0; j < taps; j++)
				sum += data[i + j] * coeff[j];
			data[history + i] = (int16_t)(sum >> shift);
			int16_t got = Teakra_DataRead(t, OUTPUT + taps + history + i, true);
			if (got != data[history + i]) {
				fprintf(stderr, "pitch %u sample %u got %d want %d\n",
				        trial, i, got, data[history + i]);
				return 1;
			}
		}
		unsigned lag = trial % 13;
		int32_t sum = 0;
		for (unsigned i = 0; i < 384; i++) {
			data[i] = (int16_t)rand_r(&seed);
			Teakra_DataWrite(t, OUTPUT + i, data[i], true);
			if (i >= lag)
				sum += (data[i] * data[i - lag]) >> 9;
		}
		uint16_t corr[] = {0, OUTPUT + lag, 383 - lag, OUTPUT + 416};
		for (unsigned i = 0; i < 4; i++)
			Teakra_DataWrite(t, 0x340 + i, corr[i], true);
		if (command(t, 5) < 0)
			return 1;
		uint32_t got = Teakra_DataRead(t, OUTPUT + 416, true) |
		        (uint32_t)Teakra_DataRead(t, OUTPUT + 417, true) << 16;
		if (got != (uint32_t)sum) {
			fprintf(stderr, "TNS lag %u got %d want %d\n", lag, (int32_t)got, sum);
			return 1;
		}
	}
	return 0;
}

int main(int argc, char **argv) {
	uint16_t program[1024];
	FILE *file = argc == 2 ? fopen(argv[1], "rb") : NULL;
	if (!file)
		return 2;
	size_t words = fread(program, 2, 1024, file);
	fclose(file);
	size_t pos = 0;
	for (unsigned n = 0; n < 4; n++) {
		if (pos + 3 > words || program[pos] != (n == 3))
			return 2;
		pos += 3 + program[pos + 2];
	}
	if (pos != words)
		return 2;
	TeakraContext *t = Teakra_Create();
	if (check_filter(t, program) || check_eq(t))
		return 1;
	int rc = compare_block(t, program);
	if (!rc)
		rc = compare(t, program);
	if (!rc)
		rc = chain(t, program, NULL);
	FILE *jobs = fopen(AAC_FIXTURE, "rb");
	if (!rc)
		rc = jobs ? chain(t, program, jobs) : 2;
	if (jobs)
		fclose(jobs);
	Teakra_Destroy(t);
	return rc;
}
