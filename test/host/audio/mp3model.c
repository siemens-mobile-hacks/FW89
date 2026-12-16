/* SPDX-License-Identifier: MIT */
/* Reference for dsp/mp3/window.asm. Compute the high half of each product
 * directly, independently of TeakLite's four 16-bit multiplies. */
#include <stdint.h>

#include <audiod/mp3_dsp.h>
#include "mp3_window.h"

static unsigned count;
static unsigned refuse;
static uint16_t taps[32 * 16 * 3];

static int window(const int32_t *blocks, const int32_t *w, int16_t *out, int channels) {
	if (!count)
		mp3_window_table(taps, w, 0, 32);
	count++;
	for (int slot = 17; slot >= 0; slot--) {
		/* Refuse after one slice, so the ARM must also overwrite partial output. */
		if (slot == 15 && refuse && count % refuse == 0)
			return -1;
		const uint16_t *p = taps;
		for (int phase = 0; phase < 32; phase++) {
			int64_t sum = 32;
			for (int k = 0; k < 16; k++, p += 3) {
				int32_t c = (int32_t)((uint32_t)p[2] << 16 | p[1]);
				sum += (int64_t)blocks[32 * slot + p[0] / 2] * c >> 32;
			}
			sum >>= 6;
			out[((17 - slot) * 32 + phase) * channels] = sum < -32768  ? -32768
			                                             : sum > 32767 ? 32767
			                                                           : (int16_t)sum;
		}
	}
	return 0;
}

void mp3model_init(unsigned refuse_every) {
	refuse = refuse_every;
	dec_mp3_dsp_init(window);
	dec_register(&dec_backend_mp3_dsp);
}

unsigned mp3model_count(void) {
	return count;
}
