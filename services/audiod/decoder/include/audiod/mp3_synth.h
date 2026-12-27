/* SPDX-License-Identifier: MIT */
/*
 * FW89's MP3 synthesis job (doc/mp3-dsp.md): one granule of one or two channels after Helix's
 * Huffman decoding, either as quantized values with their segments (the DSP dequantizes) or as
 * Helix's dequantized coefficients. The DSP program (dsp/mp3/synth.asm) and mp3_synth_run()
 * compute the same PCM, word for word.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define MP3_SYNTH_SAMPLES 576
#define MP3_SYNTH_SEGMENTS 48

/* Job header words. Channel data follows: channel 0's, then channel 1's. */
enum {
	MP3_JOB_FLAGS,
	MP3_JOB_BLOCK0, /* block type | mixed << 2 */
	MP3_JOB_BLOCK1,
	MP3_JOB_COUNT0, /* values sent; the rest of the granule is zero */
	MP3_JOB_COUNT1,
	MP3_JOB_SEGS0, /* dequantize: segments, four words each, before the values */
	MP3_JOB_SEGS1,
	MP3_JOB_HEADER
};

enum {
	MP3_JOB_RESET = 1u << 0, /* clear the synthesis state first (set by the DSP driver) */
	MP3_JOB_DEQUANT = 1u << 1,
	MP3_JOB_MS = 1u << 2,
	MP3_JOB_STEREO = 1u << 3,
};

/* A segment: values, first output index (bit 15: every third), Q14 gain fraction, right shift. */
enum { MP3_SEG_LEN, MP3_SEG_OUT, MP3_SEG_FRAC, MP3_SEG_SHIFT, MP3_SEG_WORDS };
#define MP3_SEG_STRIDE3 0x8000u

/* Largest job: two channels of 32-bit coefficients. */
#define MP3_JOB_MAX_WORDS (MP3_JOB_HEADER + 2 * 2 * MP3_SYNTH_SAMPLES)

/* The magnitude limit of a quantized value the DSP dequantizes, and of a coefficient. */
#define MP3_SYNTH_MAX_QUANT 351
#define MP3_SYNTH_COEF_LIMIT (1 << 28)

struct mp3_synth {
	int32_t overlap[2][MP3_SYNTH_SAMPLES];
	int32_t ring[2][16][32];
	uint8_t pos[2];
	int x[2][MP3_SYNTH_SAMPLES]; /* int: Helix's type */
};

void mp3_synth_reset(struct mp3_synth *s);

/* Words of a well-formed job, from its header; 0 if the header is malformed. */
size_t mp3_synth_job_words(const uint16_t *job);

/* The job's coefficients, MP3_SYNTH_SAMPLES per channel in Helix's order and scale (right only of
 * a stereo job). Its channels, -1 if the job is malformed. */
int mp3_synth_coefs(const uint16_t *job, size_t words, int *left, int *right);

/* Runs a job like the DSP: 576 frames of interleaved PCM. -1 if the job is malformed. */
int mp3_synth_run(struct mp3_synth *s, const uint16_t *job, size_t words, int16_t *pcm);

/*
 * Encodes one of Helix's dequantization segments (gain: DequantBlock's scale) whose largest
 * magnitude is max: -1 if the DSP's result could pass MP3_SYNTH_COEF_LIMIT.
 */
int mp3_synth_segment(uint16_t *seg, int len, int out, int stride, int gain, unsigned max);
