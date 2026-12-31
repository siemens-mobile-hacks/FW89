/* SPDX-License-Identifier: MIT */
#include <fw89/system/audio.h>
#include <encode/encode.h>

#include <fw89/audio.h>

_Static_assert(
        FW89_IMA_BLOCK == ENC_IMA_BLOCK && FW89_IMA_SAMPLES == ENC_IMA_BLOCK_SAMPLES, "IMA block");

void fw89_ima_encode(int *state, const int16_t *pcm, uint8_t *out) {
	struct enc_ima ima = {.index = *state};
	enc_ima_block(&ima, pcm, out);
	*state = ima.index;
}
