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

void aacmodel_init(unsigned refuse_every) {
	refuse = refuse_every;
	dec_aac_dsp_init(rotate);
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
