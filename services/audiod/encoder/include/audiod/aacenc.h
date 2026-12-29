/* SPDX-License-Identifier: MIT */
/*
 * AAC-LC encoding for recordings (D140): third_party/codecs/vo-aacenc behind a small interface.
 * One frame is 1024 samples a channel in, one raw access unit (no ADTS header) out, as an MP4
 * stores it; aacenc_config() gives the matching AudioSpecificConfig.
 */
#ifndef FW89_AUDIOD_AACENC_H
#define FW89_AUDIOD_AACENC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AACENC_FRAME     1024 /* samples a channel per frame */
#define AACENC_FRAME_MAX 768  /* bytes an access unit a channel at most (6144 bits) */
/* Samples from a sample given to aacenc_frame() to the same sample out of a decoder that plays
   the access units from the first (the encoder's look-ahead and the decoder's priming), at
   8 kHz mono, measured with FFmpeg's decoder (test/host/encode/check_rec.py). A recording starts
   its sound this much before its first picture. */
#define AACENC_DELAY 1760

struct aacenc;

/* rate: one of AAC's sampling frequencies (8000 .. 48000); channels 1 or 2; bitrate in bit/s
   (vo-aacenc clamps it to what the rate allows). NULL when out of memory or unsupported; in flash
   images also without the "codecs" package or while the store writes (errno ENOPKG, EBUSY). */
struct aacenc *aacenc_open(unsigned rate, unsigned channels, unsigned bitrate);
void aacenc_close(struct aacenc *e);

/* Bluetooth only. Limit raw stereo frames at 44.1 or 48 kHz to peak bytes.
 * Zero fixed_bps allows VBR (the peak may change without resetting the transform).
 * A nonzero rate sets fixed-size frames once, at open. False leaves the encoder unchanged. */
bool aacenc_limit(struct aacenc *e, unsigned peak, unsigned fixed_bps);
/* Flash images: how the library is opened (audiod/decoder.h). */
struct dec_library_ops;
void aacenc_set_library_ops(const struct dec_library_ops *ops);
/* The 2-byte AudioSpecificConfig: AAC LC, the rate's index, the channels. */
size_t aacenc_config(const struct aacenc *e, uint8_t out[2]);
/* AACENC_FRAME interleaved samples a channel to one access unit in out (cap bytes, at least
   AACENC_FRAME_MAX a channel). Returns its length, 0 while the encoder still fills its delay,
   or a negative errno. */
long aacenc_frame(struct aacenc *e, const int16_t *pcm, uint8_t *out, size_t cap);

#endif
