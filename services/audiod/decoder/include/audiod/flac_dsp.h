/* SPDX-License-Identifier: MIT */
/*
 * The "flac-dsp" backend (T5.1d, doc/audiod-decoders.md "FLAC on the DSP"): the ARM reads and
 * checks the frames (sync code, header CRC-8, frame CRC-16) and a frame decoder behind
 * struct dec_flac_dsp_ops turns each into PCM. On the phone that is FW89's TeakLite code
 * (platform/dsp.h dsp_flac_decode(), registered by audiod's out_dsp.c); the host tests plug in a
 * C model. A frame the decoder refuses is decoded by dr_flac on the ARM, so the output is always
 * dr_flac's, bit for bit.
 */
#ifndef FW89_AUDIOD_FLAC_DSP_H
#define FW89_AUDIOD_FLAC_DSP_H

#include <stdbool.h>
#include <stdint.h>

#include "audiod/decoder.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Streams the backend takes; others go to dr_flac (DEC_ERR_UNSUPPORTED at open). */
#define DEC_FLAC_DSP_MAX_BLOCK 4608 /* the subset's limit at 48 kHz and below */
#define DEC_FLAC_DSP_MAX_BPS   16
#define DEC_FLAC_DSP_INPUT     (20u * 1024) /* one frame and the next header */
#define DEC_FLAC_DSP_MAX_FRAME (DEC_FLAC_DSP_INPUT - 16u) /* reserve the next header */

/* One frame, CRC-checked. */
struct dec_flac_frame {
	const uint8_t *data; /* from the sync code to the CRC-16 */
	uint32_t len;
	uint16_t header_len; /* bytes before the first subframe */
	uint16_t blocksize;
	uint8_t assignment; /* channel assignment, 0-10 (RFC 9639 9.1.3) */
	uint8_t channels;
	uint8_t bps; /* 4-16 */
};

struct dec_flac_dsp_ops {
	/* Decodes f into pcm (interleaved s16, blocksize * channels samples, the way dr_flac's
	 * drflac_read_pcm_frames_s16 converts): the frame count, or DEC_ERR_* to have dr_flac
	 * decode this frame instead. */
	long (*frame)(void *ctx, const struct dec_flac_frame *f, int16_t *pcm);
	void *ctx;
};

/* Sets the frame decoder (NULL: none, open refuses every stream). Not thread-safe; called
 * before the backend is registered. */
void dec_flac_dsp_init(const struct dec_flac_dsp_ops *ops);

extern const struct dec_backend dec_backend_flac_dsp;

/* Frames decoded by the frame decoder and by dr_flac since the start or the last reset. */
struct dec_flac_dsp_stats {
	uint32_t dsp_frames;
	uint32_t arm_frames;
};
void dec_flac_dsp_stats(struct dec_flac_dsp_stats *out, bool reset);

#ifdef __cplusplus
}
#endif

#endif
