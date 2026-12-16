// SPDX-License-Identifier: MIT
/* Compare the phone's SILK resampler with libopus's generic interpolation,
   including the state saved for the next input block and unused output. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "SigProc_FIX.h"
#include "resampler_private.h"

void reference_iir(void *state, opus_int16 *out, const opus_int16 *in, opus_int32 count);

static uint32_t seed = 0x9cb3208;

static opus_int16 sample(int pattern, int i, int count) {
	switch (pattern) {
		case 0:
			return 0;
		case 1:
			return INT16_MAX;
		case 2:
			return INT16_MIN;
		case 3:
			return (i & 1) ? INT16_MAX : INT16_MIN;
		case 4:
			return i == count / 2 ? INT16_MAX : 0;
		default:
			seed = seed * 1664525u + 1013904223u;
			return (opus_int16)(seed >> 16);
	}
}

int main(void) {
	/* 16, 12 and 8 kHz input at 48 kHz output, and adjacent Q16 steps. */
	static const int steps[] = {43691, 32768, 21846, 43690, 43692};
	opus_int16 in[480], expected[3000], actual[3000];
	for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k) {
		for (int pattern = 0; pattern < 6; ++pattern) {
			silk_resampler_state_struct state = {0};
			state.batchSize = 160;
			state.invRatio_Q16 = steps[k];
			for (int n = 1; n <= 480; ++n) {
				for (int i = 0; i < n; ++i)
					in[i] = sample(pattern, i, n);
				memset(expected, 0xd5, sizeof(expected));
				memset(actual, 0xd5, sizeof(actual));
				silk_resampler_state_struct candidate = state;
				reference_iir(&state, expected, in, n);
				silk_resampler_private_IIR_FIR(&candidate, actual, in, n);
				if (memcmp(expected, actual, sizeof(expected)) ||
				        memcmp(&candidate, &state, sizeof(state))) {
					printf("mismatch at step %d, pattern %d, length %d\n", steps[k], pattern, n);
					return 1;
				}
			}
		}
	}
	return 0;
}
