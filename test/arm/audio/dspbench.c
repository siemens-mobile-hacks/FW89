/* SPDX-License-Identifier: MIT */
/*
 * audiod's ARM signal path for the instruction-count bench (dspbench.py): SECONDS of a
 * synthetic signal at IN_RATE through the resampler to the output rate, the EQ (all five bands
 * active) and the volume gain, in decode-sized chunks as the player runs them.
 *
 *   dspbench.elf none|resample|eq|all IN_RATE CHANNELS SECONDS
 *
 * Prints JSON: the output rate and frames.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/pipeline.h"

#define CHUNK 1152

int main(int argc, char **argv) {
	if (argc < 5)
		return 2;
	const char *mode = argv[1];
	unsigned int rate = (unsigned int)atoi(argv[2]), ch = (unsigned int)atoi(argv[3]);
	unsigned int out_rate = audiod_out_rate(rate);
	size_t frames = (size_t)(atof(argv[4]) * rate), done = 0, out_frames = 0;
	bool rs = !strcmp(mode, "resample") || !strcmp(mode, "all");
	bool eq_on = !strcmp(mode, "eq") || !strcmp(mode, "all");
	static int16_t in[CHUNK * 2], out[8192 * 2];
	static const int8_t rock[AUDIOD_EQ_BANDS] = {4, 1, -2, 1, 4};
	struct audiod_resampler r;
	struct audiod_eq eq;
	uint32_t seed = 1;

	audiod_resampler_init(&r, rate, ch, out_rate);
	audiod_eq_init(&eq, out_rate);
	audiod_eq_set(&eq, rock);
	while (done < frames) {
		size_t n = frames - done < CHUNK ? frames - done : CHUNK, m = n;

		for (size_t i = 0; i < n * ch; i++) {
			seed = seed * 1664525u + 1013904223u;
			in[i] = (int16_t)(seed >> 18);
		}
		if (rs) {
			m = audiod_resample(&r, in, n, out, 8192);
		} else {
			for (size_t i = 0; i < n; i++)
				out[2 * i] = out[2 * i + 1] = in[i * ch];
		}
		if (eq_on) {
			audiod_eq_process(&eq, out, m);
			audiod_gain(out, m * 2, 20000);
		}
		out_frames += m;
		done += n;
	}
	printf("{\"out_rate\": %u, \"frames\": %lu, \"check\": %d}\n", out_rate,
	        (unsigned long)out_frames, out[0]);
	audiod_resampler_free(&r);
	return 0;
}
