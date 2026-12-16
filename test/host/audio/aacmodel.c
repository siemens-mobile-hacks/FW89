/* SPDX-License-Identifier: MIT */
/* Compute each signed product directly instead of combining 16-bit halves. */
#include <stdint.h>

#include "audiod/aac_dsp.h"

static unsigned count, short_count, post_count, slices, refuse;

static int32_t normalize(int32_t v, int shift) {
	return shift < 0 ? v >> 1 : (int32_t)((uint32_t)v << shift);
}

static int rotate(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift,
        unsigned length, int post) {
	unsigned pairs = 0;
	count++;
	if (post)
		post_count++;
	if (length == 64)
		short_count++;
	for (unsigned i = 0; i < length; i++) {
		if ((pairs == 80 || (length == 64 && i == 32)) && refuse && count % refuse == 0) {
			slices++;
			return -1;
		}
		unsigned idx = length == 64 ? 32 * (i % 4) + 8 * (i / 4 % 4) + 2 * (i / 16)
		                            : 512 * (i % 2) + 2 * (i / 2);
		int64_t x = post ? data[idx] : normalize(data[2 * i], shift);
		int64_t y = post ? data[idx + 1] : normalize(data[2 * length - 1 - 2 * i], shift);
		if (x || y)
			pairs++;
		int16_t c = (int16_t)(twiddle[i] >> 16);
		int16_t s = (int16_t)twiddle[i];
		out[2 * i] = (int32_t)((y * c >> 16) + (-x * s >> 16));
		out[2 * i + 1] = (int32_t)(-((x * c >> 16) + (y * s >> 16)));
	}
	slices += (pairs + 79) / 80;
	return 0;
}

static unsigned ffts;

/* The two halves share twiddles but the second rotates another quarter turn. */
static int split(const int32_t *data, const int32_t *w, int32_t *out, int exp) {
	for (unsigned i = 0; i < 256; i++) {
		unsigned k = 2 * i, j = i % 128;
		int32_t r = (int32_t)((uint32_t)data[k] - data[k + 512]);
		int32_t im = (int32_t)((uint32_t)data[k + 1] - data[k + 513]);
		out[k] = (int32_t)((uint32_t)data[k] + data[k + 512]) >> exp;
		out[k + 1] = (int32_t)((uint32_t)data[k + 1] + data[k + 513]) >> exp;
		if (!j) {
			out[k + 512] = (i ? im : r) >> exp;
			out[k + 513] = i ? -(r >> exp) : im >> exp;
		} else {
			int16_t c = w[j - 1] >> 16, s = (int16_t)w[j - 1];
			int64_t x = r >> (exp - 4), y = im >> (exp - 4);
			int32_t re = (int32_t)((x * c >> 16) + (y * s >> 16));
			int32_t imag = (int32_t)((y * c >> 16) + (-x * s >> 16));
			out[k + 512] = (i < 128 ? re : imag) >> 3;
			out[k + 513] = (i < 128 ? imag : -re) >> 3;
		}
		if (refuse && ffts % refuse == 0 && i == 127)
			return -1;
	}
	return 0;
}

/* Radix-four decimation in frequency. Compute in wide intermediates so
 * the model has no dependency on the DSP accumulator or multiply modes. */
static int fft(const int32_t *data, const int32_t *w, int32_t *out, int exp, unsigned points) {
	ffts++;
	slices += points == 64 ? 1 : 8;
	if (points == 512)
		return split(data, w, out, exp);
	for (unsigned step = points / 4; step; step /= 4) {
		unsigned in_shift = exp && step == 16 ? 2 : 0;
		unsigned shift = exp && step == 16 ? exp - 2 : 0;
		for (unsigned base = 0; base < points; base += step * 4) {
			for (unsigned j = 0; j < step; j++) {
				int64_t r[4], i[4];
				for (unsigned k = 0; k < 4; k++) {
					unsigned index = 2 * (base + j + k * step);
					r[k] = data[index] >> in_shift;
					i[k] = data[index + 1] >> in_shift;
				}
				int64_t re[] = {r[0] + r[1] + r[2] + r[3], r[0] - r[2] + i[1] - i[3],
				        r[0] - r[1] + r[2] - r[3], r[0] - r[2] - i[1] + i[3]};
				int64_t im[] = {i[0] + i[1] + i[2] + i[3], i[0] - i[2] - r[1] + r[3],
				        i[0] - i[1] + i[2] - i[3], i[0] - i[2] + r[1] - r[3]};
				for (unsigned k = 0; k < 4; k++) {
					unsigned index = 2 * (base + j + k * step);
					int64_t x = re[k] >> shift, y = im[k] >> shift;
					if (j && k) {
						int32_t t = w[3 * (j - 1) + k - 1];
						int16_t c = t >> 16, s = (int16_t)t;
						int factor = exp ? 2 : 1;
						if (!exp) {
							x = (int32_t)(2 * x);
							y = (int32_t)(2 * y);
						}
						out[index] = factor * ((x * c >> 16) + (y * s >> 16));
						out[index + 1] = factor * ((y * c >> 16) + (-x * s >> 16));
					} else {
						out[index] = x;
						out[index + 1] = y;
					}
				}
			}
		}
		if (refuse && ffts % refuse == 0)
			return -1;
		data = out;
		w += 3 * (step - 1);
	}
	return 0;
}

unsigned aacmodel_ffts(void) {
	return ffts;
}

void aacmodel_init(unsigned refuse_every) {
	refuse = refuse_every;
	dec_aac_dsp_init(rotate, fft);
	dec_set_force_dsp_codecs(true);
	dec_register(&dec_backend_aac_dsp);
	dec_register(&dec_backend_m4a_dsp);
}

unsigned aacmodel_count(void) {
	return count;
}

unsigned aacmodel_short_count(void) {
	return short_count;
}

unsigned aacmodel_post_count(void) {
	return post_count;
}

unsigned aacmodel_slices(void) {
	return slices;
}
