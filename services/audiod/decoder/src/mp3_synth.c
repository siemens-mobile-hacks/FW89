/* SPDX-License-Identifier: MIT */
/*
 * The C model of dsp/mp3/synth.asm: the same operations in the same order, so the PCM matches
 * the DSP's word for word (doc/mp3-dsp.md). The DSP's sums don't saturate and never reach its
 * 36-bit accumulator's limit (each is at most 18 products of 32-bit values by 16-bit
 * coefficients over 65536); a stored result keeps its low 32 bits.
 */
#include <audiod/mp3_synth.h>

#include <stdbool.h>
#include <string.h>

#include "mp3_synth_tables.h"

static int32_t wrap(int64_t v) {
	return (int32_t)(uint32_t)v;
}

/* acc + x * c / 65536 as the DSP's two multiplies form it: the unsigned low half's product
 * shifted down (maa), then the signed high half's (macsu). Their sum is floor(c * x / 65536)
 * exactly, as c times the high half is a whole multiple of 65536: one multiply here. */
static int64_t mac(int64_t acc, int32_t x, int16_t c) {
	return acc + (((int64_t)c * x) >> 16);
}

void mp3_synth_reset(struct mp3_synth *s) {
	memset(s, 0, sizeof(*s));
}

size_t mp3_synth_job_words(const uint16_t *job) {
	unsigned channels = job[MP3_JOB_FLAGS] & MP3_JOB_STEREO ? 2 : 1;
	bool dequant = job[MP3_JOB_FLAGS] & MP3_JOB_DEQUANT;
	size_t words = MP3_JOB_HEADER;

	for (unsigned ch = 0; ch < channels; ch++) {
		unsigned count = job[MP3_JOB_COUNT0 + ch], segs = job[MP3_JOB_SEGS0 + ch];
		if (count > MP3_SYNTH_SAMPLES || segs > MP3_SYNTH_SEGMENTS)
			return 0;
		words += dequant ? segs * MP3_SEG_WORDS + count : 2 * count;
	}
	return words;
}

static bool dequantize(int *x, const uint16_t *segs, unsigned nsegs, const uint16_t *values,
        unsigned count) {
	memset(x, 0, MP3_SYNTH_SAMPLES * sizeof(*x));
	unsigned at = 0;
	for (unsigned g = 0; g < nsegs; g++, segs += MP3_SEG_WORDS) {
		unsigned len = segs[MP3_SEG_LEN], out = segs[MP3_SEG_OUT] & 0x7fff;
		unsigned stride = segs[MP3_SEG_OUT] & MP3_SEG_STRIDE3 ? 3 : 1;
		int16_t frac = (int16_t)segs[MP3_SEG_FRAC];
		int shift = (int16_t)segs[MP3_SEG_SHIFT];
		if (at + len > count || out + (len ? (len - 1) * stride : 0) >= MP3_SYNTH_SAMPLES)
			return false;
		for (unsigned i = 0; i < len; i++, at++) {
			uint16_t h = values[at];
			unsigned q = h & 0x1ff;
			int64_t v = mac(0, q <= MP3_SYNTH_MAX_QUANT ? mp3_synth_p43[q] : 0, frac);
			v = shift >= 0 ? v >> (shift > 31 ? 31 : shift) : v * ((int64_t)1 << -shift);
			x[out + i * stride] = wrap(h & 0x8000 ? -v : v);
		}
	}
	return true;
}

static void alias(int *x, int bounds) {
	for (int sb = 1; sb <= bounds; sb++) {
		for (int i = 0; i < 8; i++) {
			int32_t lo = x[18 * sb - 1 - i], hi = x[18 * sb + i];
			int64_t a = mac(mac(0, lo, mp3_synth_cs[i]), hi, (int16_t)-mp3_synth_ca[i]);
			int64_t b = mac(mac(0, hi, mp3_synth_cs[i]), lo, mp3_synth_ca[i]);
			x[18 * sb - 1 - i] = wrap(a * 2);
			x[18 * sb + i] = wrap(b * 2);
		}
	}
}

/* IMDCT, window and overlap of each subband, in place; then frequency inversion. */
static void imdct(int *x, int32_t *overlap, int block, bool mixed) {
	for (int sb = 0; sb < 32; sb++) {
		int *X = x + 18 * sb;
		int32_t z[36] = {0};
		if (block == 2 && !(mixed && sb < 2)) {
			for (int w = 0; w < 3; w++) {
				int32_t y[6];
				for (int i = 0; i < 6; i++) {
					int64_t acc = 0;
					for (int k = 0; k < 6; k++)
						acc = mac(acc, X[3 * k + w], mp3_synth_imdct_short[i][k]);
					y[i] = wrap(acc);
				}
				for (int i = 0; i < 12; i++) {
					int src = i < 3 ? 2 - i : i < 9 ? i - 3 : 14 - i;
					int32_t *o = &z[6 + 6 * w + i];
					*o = wrap(mac(*o, y[src], mp3_synth_short_window[i]));
				}
			}
		} else {
			int kind = block == 1 ? 1 : block == 3 ? 2 : 0;
			int32_t y[18];
			for (int i = 0; i < 18; i++) {
				int64_t acc = 0;
				for (int k = 0; k < 18; k++)
					acc = mac(acc, X[k], mp3_synth_imdct_long[i][k]);
				y[i] = wrap(acc);
			}
			for (int i = 0; i < 36; i++) {
				int src = i < 9 ? 8 - i : i < 27 ? i - 9 : 44 - i;
				z[i] = wrap(mac(0, y[src], mp3_synth_long_window[kind][i]));
			}
		}
		for (int i = 0; i < 18; i++) {
			int64_t v = (int64_t)z[i] + overlap[18 * sb + i];
			overlap[18 * sb + i] = z[18 + i];
			X[i] = wrap(sb & i & 1 ? -v : v);
		}
	}
}

static void polyphase(struct mp3_synth *s, int ch, const int *x, int16_t *pcm, int stride) {
	for (int t = 0; t < 18; t++) {
		int32_t e[16], o[16];
		for (int k = 0; k < 16; k++) {
			int32_t a = x[18 * k + t], b = x[18 * (31 - k) + t];
			e[k] = wrap((int64_t)a + b);
			o[k] = wrap((int64_t)a - b);
		}
		unsigned pos = s->pos[ch] = (s->pos[ch] + 1) & 15;
		int32_t *row = s->ring[ch][pos];
		for (int j = 0; j < 32; j++) {
			const int32_t *u = j & 1 ? o : e;
			int64_t acc = 0;
			for (int k = 0; k < 16; k++)
				acc = mac(acc, u[k], mp3_synth_dct[j][k]);
			row[j] = wrap(acc);
		}
		for (int i = 0; i < 32; i++) {
			int64_t acc = 1 << (MP3_SYNTH_PCM_SHIFT - 1);
			for (int a = 0; a < 16; a += 2)
				acc = mac(acc, s->ring[ch][(pos - a) & 15][mp3_synth_col_a[i]],
				        mp3_synth_window[i][a / 2]);
			for (int a = 1; a < 16; a += 2)
				acc = mac(acc, s->ring[ch][(pos - a) & 15][mp3_synth_col_b[i]],
				        mp3_synth_window[i][8 + a / 2]);
			acc >>= MP3_SYNTH_PCM_SHIFT;
			acc = acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc;
			pcm[(32 * t + i) * stride] = (int16_t)acc;
		}
	}
}

int mp3_synth_coefs(const uint16_t *job, size_t words, int *left, int *right) {
	size_t need = mp3_synth_job_words(job);
	if (!need || words < need)
		return -1;
	uint16_t flags = job[MP3_JOB_FLAGS];
	int channels = flags & MP3_JOB_STEREO ? 2 : 1;
	bool dequant = flags & MP3_JOB_DEQUANT;

	const uint16_t *data = job + MP3_JOB_HEADER;
	for (int ch = 0; ch < channels; ch++) {
		int *x = ch ? right : left;
		unsigned count = job[MP3_JOB_COUNT0 + ch];
		if (dequant) {
			unsigned segs = job[MP3_JOB_SEGS0 + ch];
			if (!dequantize(x, data, segs, data + segs * MP3_SEG_WORDS, count))
				return -1;
			data += segs * MP3_SEG_WORDS + count;
		} else {
			for (unsigned i = 0; i < MP3_SYNTH_SAMPLES; i++) {
				uint32_t v = i < count ? data[2 * i] | (uint32_t)data[2 * i + 1] << 16 : 0;
				x[i] = (int32_t)v;
			}
			data += 2 * count;
		}
	}
	if (dequant && (flags & MP3_JOB_MS) && channels == 2) {
		for (int i = 0; i < MP3_SYNTH_SAMPLES; i++) {
			int32_t m = left[i], d = right[i];
			left[i] = wrap((int64_t)m + d);
			right[i] = wrap((int64_t)m - d);
		}
	}
	return channels;
}

int mp3_synth_run(struct mp3_synth *s, const uint16_t *job, size_t words, int16_t *pcm) {
	if (!mp3_synth_job_words(job) || words < mp3_synth_job_words(job))
		return -1;
	if (job[MP3_JOB_FLAGS] & MP3_JOB_RESET) {
		memset(s->overlap, 0, sizeof(s->overlap));
		memset(s->ring, 0, sizeof(s->ring));
		memset(s->pos, 0, sizeof(s->pos));
	}
	int channels = mp3_synth_coefs(job, words, s->x[0], s->x[1]);
	for (int ch = 0; ch < channels; ch++) {
		int block = job[MP3_JOB_BLOCK0 + ch] & 3;
		bool mixed = job[MP3_JOB_BLOCK0 + ch] & 4;
		alias(s->x[ch], block != 2 ? 31 : mixed ? 1 : 0);
		imdct(s->x[ch], s->overlap[ch], block, mixed);
		polyphase(s, ch, s->x[ch], pcm + ch, channels);
	}
	return channels < 0 ? -1 : 0;
}

int mp3_synth_segment(uint16_t *seg, int len, int out, int stride, int gain, unsigned max) {
	int shift = (gain >> 2) - 8;
	int16_t frac = mp3_synth_frac[gain & 3];
	if (max > MP3_SYNTH_MAX_QUANT || len < 0 || out < 0 || out >= MP3_SYNTH_SAMPLES)
		return -1;
	if (shift < 0) {
		if (shift < -31 || mac(0, mp3_synth_p43[max], frac) * ((int64_t)1 << -shift) >=
		                MP3_SYNTH_COEF_LIMIT)
			return -1;
	}
	seg[MP3_SEG_LEN] = (uint16_t)len;
	seg[MP3_SEG_OUT] = (uint16_t)(out | (stride == 3 ? MP3_SEG_STRIDE3 : 0));
	seg[MP3_SEG_FRAC] = (uint16_t)frac;
	seg[MP3_SEG_SHIFT] = (uint16_t)(shift > 31 ? 31 : shift);
	return 0;
}
