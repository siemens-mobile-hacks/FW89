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

/* The even samples of the 8-band synthesis are the 4-band one of the lower bands: the same
 * transform, and a window that differs by a thousandth. The bands are mixed before it, so it runs
 * once. */
int bt_sbc_decode_half(
        sbc_t *s, const uint8_t *data, unsigned size, struct sbc_frame *frame, int16_t *pcm) {
	enum {
		BANDS = 8,
		KEPT = 4
	};
	sbc_bits_t bits;
	int crc;
	if (size < SBC_HEADER_SIZE)
		return -1;
	sbc_setup_bits(&bits, SBC_BITS_READ, (void *)data, SBC_HEADER_SIZE);
	if (!decode_header(&bits, frame, &crc) || sbc_bits_error(&bits) || frame->nsubbands != BANDS ||
	        size < sbc_get_frame_size(frame) || compute_crc(frame, data, size) != crc)
		return -1;
	sbc_setup_bits(&bits, SBC_BITS_READ, (void *)(data + SBC_HEADER_SIZE),
	        sbc_get_frame_size(frame) - SBC_HEADER_SIZE);

	int factors[2][SBC_MAX_SUBBANDS], nbits[2][SBC_MAX_SUBBANDS];
	unsigned channels = 1 + (frame->mode != SBC_MODE_MONO);
	/* The band's sum is in the first channel; the lowest band has the highest bit. */
	unsigned joint = frame->mode == SBC_MODE_JOINT_STEREO ? sbc_get_bits(&bits, BANDS) : 0;
	for (unsigned c = 0; c < channels; c++)
		for (unsigned b = 0; b < BANDS; b++)
			factors[c][b] = (int)sbc_get_bits(&bits, 4);
	compute_nbits(frame, factors, nbits);
	if (frame->mode == SBC_MODE_DUAL_CHANNEL)
		compute_nbits(frame, factors + 1, nbits + 1);

	int top = 0;
	unsigned skipped[2] = {0, 0};
	for (unsigned c = 0; c < channels; c++)
		for (unsigned b = 0; b < BANDS; b++) {
			if (b >= KEPT)
				skipped[c] += (unsigned)nbits[c][b];
			else if (factors[c][b] > top)
				top = factors[c][b];
		}
	/* 16 bits hold the loudest band, as in decode_frame(). */
	int scale = 14 - top;
	struct {
		unsigned mul;
		int bits, shift;
		bool used;
	} q[2][KEPT];
	for (unsigned c = 0; c < channels; c++)
		for (unsigned b = 0; b < KEPT; b++) {
			bool sum = joint & (0x80 >> b);
			int n = nbits[c][b];
			q[c][b].bits = n;
			q[c][b].mul = n ? (1u << 28) / ((1u << n) - 1) : 0;
			q[c][b].shift = 27 - factors[c][b] - scale + (channels == 2 && !sum);
			q[c][b].used = n && !(c && sum);
		}

	int16_t alignas(sizeof(int)) bands[KEPT];
	for (int i = 0; i < frame->nblocks; i++) {
		int mix[KEPT] = {0};
		for (unsigned c = 0; c < channels; c++) {
			for (unsigned b = 0; b < KEPT; b++) {
				unsigned v = sbc_get_bits(&bits, (unsigned)q[c][b].bits);
				if (q[c][b].used)
					mix[b] += ((int)((2 * v + 1) * q[c][b].mul) - (1 << 28)) >> q[c][b].shift;
			}
			for (unsigned left = skipped[c]; left; left -= left < 32 ? left : 32)
				sbc_get_bits(&bits, left < 32 ? left : 32);
		}
		for (unsigned b = 0; b < KEPT; b++)
			bands[b] = (int16_t)mix[b];
		sbc_synthesize_4_c(&s->dstates[0], bands, scale, pcm + KEPT * i, 1);
	}
	return 0;
}
