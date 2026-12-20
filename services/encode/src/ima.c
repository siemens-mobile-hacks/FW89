/* SPDX-License-Identifier: MIT */
/* IMA ADPCM (the IMA's 1992 recommendation) in Microsoft's WAVE block layout. */
#include <encode/encode.h>

static const int16_t steps[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34,
        37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
        253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282,
        1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
        5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
        22385, 24623, 27086, 29794, 32767};

static const int8_t moves[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static unsigned code(int *pred, int *index, int sample) {
	int step = steps[*index], diff = sample - *pred, delta = step >> 3;
	unsigned c = 0;
	if (diff < 0) {
		c = 8;
		diff = -diff;
	}
	if (diff >= step) {
		c |= 4;
		diff -= step;
		delta += step;
	}
	step >>= 1;
	if (diff >= step) {
		c |= 2;
		diff -= step;
		delta += step;
	}
	step >>= 1;
	if (diff >= step) {
		c |= 1;
		delta += step;
	}
	int p = *pred + (c & 8 ? -delta : delta);
	*pred = p < -32768 ? -32768 : p > 32767 ? 32767 : p;
	int i = *index + moves[c & 7];
	*index = i < 0 ? 0 : i > 88 ? 88 : i;
	return c;
}

void enc_ima_block(struct enc_ima *s, const int16_t *pcm, uint8_t *out) {
	int pred = pcm[0], index = s->index;
	out[0] = (uint8_t)pred;
	out[1] = (uint8_t)((unsigned)pred >> 8);
	out[2] = (uint8_t)index;
	out[3] = 0;
	for (unsigned i = 1, k = 4; i < ENC_IMA_BLOCK_SAMPLES; i += 2, k++) {
		unsigned lo = code(&pred, &index, pcm[i]);
		unsigned hi = code(&pred, &index, pcm[i + 1]);
		out[k] = (uint8_t)(lo | hi << 4);
	}
	s->index = index;
}
