/* SPDX-License-Identifier: MIT */
#include "sbc_encoder.h"
#include <platform/dsp.h>

/* libsbc's bit allocator, joint stereo and CRC helpers are file-local.
 * Build its source once, here, so both encoders use the same packing. */
#include "sbc.c"

_Static_assert(SBC_MAX_SAMPLES == 128, "SBC plane stride");

int bt_sbc_encode(struct bt_sbc *s, const int16_t *pcm, const struct sbc_frame *frame,
                  uint8_t *out, unsigned size) {
	if (frame->nblocks != 16 || frame->nsubbands != 8 || frame->mode == SBC_MODE_MONO ||
	    size != sbc_get_frame_size(frame))
		return -1;
	int16_t alignas(sizeof(int)) bands[2][SBC_MAX_SAMPLES];
	if (!dsp_sbc_analyze(pcm, s->history, bands[0], &s->cookie)) {
		if (s->dsp) {
			/* Reconstruct the nine preceding blocks, including the delayed
			 * half of the final window, only on a route transition. */
			sbc_reset(&s->arm);
			for (unsigned c = 0; c < 2; c++)
				for (unsigned i = 0; i < 72; i += 8)
					analyze_8(s->arm.estates + c, s->history + 2 * i + c, 2, bands[c]);
		}
		memcpy(s->history, pcm + 112, sizeof(s->history));
		s->dsp = false;
		s->fallback++;
		return sbc_encode(&s->arm, pcm, 2, pcm + 1, 2, frame, out, size);
	}
	memcpy(s->history, pcm + 112, sizeof(s->history));
	s->dsp = true;
	s->offloaded++;
	return bt_sbc_pack(bands[0], frame, out, size);
}

int bt_sbc_pack(int16_t *samples, const struct sbc_frame *frame, uint8_t *out, unsigned size) {
	int16_t (*bands)[SBC_MAX_SAMPLES] = (void *)samples;
	if (size != sbc_get_frame_size(frame))
		return -1;
	sbc_bits_t bits;
	sbc_setup_bits(&bits, SBC_BITS_WRITE, out + SBC_HEADER_SIZE, size - SBC_HEADER_SIZE);
	encode_frame(&bits, frame, bands);
	sbc_flush_bits(&bits);
	sbc_setup_bits(&bits, SBC_BITS_WRITE, out, SBC_HEADER_SIZE);
	encode_header(&bits, frame);
	sbc_flush_bits(&bits);
	put_crc(frame, out, size);
	return 0;
}
