/* SPDX-License-Identifier: MIT */
/* Compare internal subbands before quantization, then encode the DSP result
 * with the reference bit allocator and compare every byte including CRC. */
#include <stdio.h>
#include <stdlib.h>
#include <teakra/teakra_c.h>

/* The reference analysis and packing functions have internal linkage. */
#include "sbc_encoder.c"

enum { INPUT = 0xd380, OUTPUT = INPUT, DONE = 0xd521, HISTORY = 72, SAMPLES = 128 };

static int run(TeakraContext *t, const uint16_t *program, const int16_t *input, int16_t *out) {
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
	for (unsigned i = 0; i < HISTORY + SAMPLES; i++)
		Teakra_DataWrite(t, i < HISTORY ? 0xf4a0 + i : INPUT + i, input[i], true);
	Teakra_DataWrite(t, DONE, 0, true);
	int steps = 0;
	while (!Teakra_DataRead(t, DONE, true) && steps < 20000) {
		Teakra_Run(t, 10);
		steps += 10;
	}
	for (unsigned i = 0; i < HISTORY; i++)
		if ((int16_t)Teakra_DataRead(t, 0xf4a0 + i, true) != input[SAMPLES + i])
			return -1;
	if (steps >= 20000)
		return -1;
	for (unsigned i = 0; i < SAMPLES; i++)
		out[i] = (int16_t)Teakra_DataRead(t, OUTPUT + i, true);
	return steps;
}

static int16_t alignas(sizeof(int)) bands[2][SBC_MAX_SAMPLES];
static bool use_dsp;

bool dsp_sbc_analyze(const int16_t *pcm, int16_t *out, unsigned *cookie) {
	(void)cookie;
	(void)pcm;
	if (use_dsp)
		memcpy(out, bands, sizeof(bands));
	return use_dsp;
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
		for (unsigned c = 0; c < 2; c++) {
			int16_t expected[SAMPLES];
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
			analyze(history + c, &f, src, 1, expected);
			int steps = run(t, program, pcm[c], bands[c]);
			if (steps < 0) {
				fprintf(stderr, "DSP timeout\n");
				return 1;
			}
			if ((unsigned)steps > max_steps)
				max_steps = steps;
			for (unsigned i = 0; i < SAMPLES; i++)
				if (expected[i] != bands[c][i]) {
					fprintf(stderr, "frame %u channel %u sample %u expected %d got %d\n",
					        frame, c, i, expected[i], bands[c][i]);
					return 1;
				}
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
	printf("PASS 128 stereo frames, 32768 subband values, up to %u steps per channel\n", max_steps);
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
	int rc = compare(t, program);
	Teakra_Destroy(t);
	return rc;
}
