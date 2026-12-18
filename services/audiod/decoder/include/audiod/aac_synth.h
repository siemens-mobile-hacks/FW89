/* SPDX-License-Identifier: MIT */
/*
 * AAC-LC synthesis jobs (doc/aac-dsp.md): one channel element of a frame after Helix's Huffman
 * decoding, one or two channels. dsp/aac/synth.asm runs a job on the DSP; aac_synth_run() is its
 * C model and gives the same PCM, word for word.
 *
 * After the header, for each channel either
 *   (AAC_JOB_DEQUANT) its segments, its quantized values (a magnitude of 255 or less | sign),
 *   its patches (values set after dequantization) and its TNS filters, or
 *   its coefficients: an exponent per 16 of them (0..16), then the 16-bit mantissas;
 * then the stereo bands. Coefficients lie as Helix's do: short blocks window after window.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AAC_SYNTH_SAMPLES 1024

#define AAC_JOB_FLAGS        0
#define AAC_JOB_RESET        0x0001u /* the overlap starts at zero (the driver sets it) */
#define AAC_JOB_DEQUANT      0x0002u
#define AAC_JOB_STEREO       0x0008u
#define AAC_JOB_WIN0         1 /* window sequence | shape << 2 | previous shape << 3 */
#define AAC_JOB_COUNT0       3 /* values, or coefficients */
#define AAC_JOB_SEGS0        5 /* segments, or exponents */
#define AAC_JOB_PATCH0       7
#define AAC_JOB_TNS0         9 /* words of TNS filters */
#define AAC_JOB_STEREO_BANDS 11
#define AAC_JOB_HEADER       12
/* D:6820-7127, the job area MP3 uses (dsp/mp3/layout.inc); the PCM overwrites the job. */
#define AAC_JOB_MAX_WORDS 2312

/* first coefficient | (windows - 1) << 12, length, gain (scale factor - 100). A band of short
 * windows repeats 128 coefficients on; its values come window after window. */
#define AAC_SEG_WORDS          3
#define AAC_SEG_WINDOWS_SHIFT  12
#define AAC_VALUE_SIGN         0x8000u
#define AAC_VALUE_MAX          255
/* coefficient, its value: low half, high half */
#define AAC_PATCH_WORDS 3
/* first coefficient filtered, length, order | 0x100 downwards, shift; then order coefficients */
#define AAC_TNS_WORDS     4
#define AAC_TNS_DOWN      0x100u
#define AAC_TNS_MAX_ORDER 20
/* first coefficient | (windows - 1) << 12, length, factor (0: mid/side, else intensity: signed
 * Q14), shift */
#define AAC_ST_WORDS 4

struct aac_synth {
	int16_t ov[2][AAC_SYNTH_SAMPLES]; /* overlap: PCM / 2 */
	int32_t x[2][AAC_SYNTH_SAMPLES];
	int32_t carry[128];
	int32_t t[64];
};

void aac_synth_reset(struct aac_synth *s);
/* The words of a well-formed job, 0 for a malformed header. */
size_t aac_synth_job_words(const uint16_t *job);
/* The PCM of the job's channels, interleaved: -1 for a malformed job. */
int aac_synth_run(struct aac_synth *s, const uint16_t *job, size_t words, int16_t *pcm);

/* For building jobs. A segment of the given gain and largest magnitude: 0, or -1 if its values
 * would overflow (then the element goes to Helix's dequantizer). */
int aac_synth_segment(uint16_t *seg, int first, int windows, int len, int gain, unsigned max);
/* A gain below this dequantizes every value of a band to zero. */
#define AAC_SYNTH_GAIN_MIN (-76)
/* The value of a magnitude above AAC_VALUE_MAX, with Helix's clipping. */
int32_t aac_synth_big(unsigned q, int gain, bool negative);
/* A TNS filter from Helix's Q20 LPC coefficients: its words, 0 if the order is too high. */
size_t aac_synth_tns(uint16_t *w, int start, int len, bool down, int order, const int *lpc);
/* An intensity stereo band of the right channel's scale factor: its factor and shift. */
void aac_synth_intensity(int sf, bool negative, uint16_t *factor, uint16_t *shift);
