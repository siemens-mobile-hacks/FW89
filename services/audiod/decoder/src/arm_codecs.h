/* SPDX-License-Identifier: MIT */
/*
 * The ARM decoders behind dec_aac.c, dec_mp3.c and dec_flac_dsp.c: PacketVideo's and dr_flac. They
 * play what Helix and the DSP don't. In SGOLD2 flash images each is a library of the "codecs"
 * package (DEC_CODEC_LIBRARIES, D131), in RAM only while a stream needs it: dec_library.c opens it
 * then. Other builds link them.
 */
#ifndef FW89_AUDIOD_ARM_CODECS_H
#define FW89_AUDIOD_ARM_CODECS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pvmp3decoder_api.h"
#include "pvmp4audiodecoder_api.h"

struct dec_pvaac {
	uint32_t (*memory)(void);
	Int (*init)(tPVMP4AudioDecoderExternal *ext, void *mem);
	Int (*config)(tPVMP4AudioDecoderExternal *ext, void *mem);
	Int (*frame)(tPVMP4AudioDecoderExternal *ext, void *mem);
};
struct dec_pvmp3 {
	uint32_t (*memory)(void);
	void (*init)(tPVMP3DecoderExternal *ext, void *mem);
	ERROR_CODE (*frame)(tPVMP3DecoderExternal *ext, void *mem);
	void (*reset)(void *mem);
};
/* BLOCK frames of the FLAC stream BUF (N bytes) into PCM: their count, or DEC_ERR_CORRUPT. */
typedef long dec_drflac(const uint8_t *buf, size_t n, uint32_t block, int16_t *pcm);

extern const struct dec_pvaac dec_pvaac;
extern const struct dec_pvmp3 dec_pvmp3;
dec_drflac dec_drflac_frames;

/* The decoder, held until the matching _close: DEC_OK, DEC_ERR_NOMEM, or DEC_ERR_UNSUPPORTED
 * without the package (or while the store writes). */
#ifdef DEC_CODEC_LIBRARIES
int dec_pvaac_open(const struct dec_pvaac **d);
void dec_pvaac_close(void);
int dec_pvmp3_open(const struct dec_pvmp3 **d);
void dec_pvmp3_close(void);
int dec_drflac_open(dec_drflac **d);
void dec_drflac_close(void);
#else
static inline int dec_pvaac_open(const struct dec_pvaac **d) {
	*d = &dec_pvaac;
	return 0;
}
static inline void dec_pvaac_close(void) {
}
static inline int dec_pvmp3_open(const struct dec_pvmp3 **d) {
	*d = &dec_pvmp3;
	return 0;
}
static inline void dec_pvmp3_close(void) {
}
static inline int dec_drflac_open(dec_drflac **d) {
	*d = dec_drflac_frames;
	return 0;
}
static inline void dec_drflac_close(void) {
}
#endif

#endif
