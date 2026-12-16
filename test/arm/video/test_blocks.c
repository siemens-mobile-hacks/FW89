// SPDX-License-Identifier: MIT
/* Exercise the ARM926 block DSP selected by the phone's FFmpeg build. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "libavcodec/blockdsp.h"

#if !HAVE_ARMV5TE || !FW89_LAVC_8BIT || defined(__thumb__)
#error "This test requires the ARMv5TE block clear"
#endif

/* ARM926 has no NEON runtime override. */
int av_get_cpu_flags(void) {
	return 0;
}

int main(void) {
	BlockDSPContext dsp;
	ff_blockdsp_init(&dsp);
	_Alignas(8) int16_t samples[448];
	uint8_t expected[sizeof(samples)];

	for (unsigned int value = 0; value < 256; ++value) {
		for (int at = 24; at < 28; ++at) {
			memset(samples, value, sizeof(samples));
			memset(expected, value, sizeof(expected));
			memset(expected + at * sizeof(*samples), 0, 6 * 64 * sizeof(*samples));
			dsp.clear_blocks(samples + at);
			if (memcmp(samples, expected, sizeof(samples))) {
				printf("block clear failed at offset %d, fill %u\n", at, value);
				return 1;
			}
		}
	}
	return 0;
}
