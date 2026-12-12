/* SPDX-License-Identifier: MIT */
/*
 * The sound the engine decodes itself (doc/video.md, "Sound"): what audiod's decoders don't
 * take from a feed. Packets in, 16-bit PCM out, mono or stereo: more channels are mixed down
 * to stereo. FFmpeg's integer decoders (FLAC, AAC for more than two channels, AC-3, MP2, PCM,
 * ADPCM), Tremor for Vorbis and libopus for Opus: FFmpeg's Vorbis and Opus decoders are
 * floating point, which the ARM926 runs in software (doc/video.md, "Speed").
 */
#ifndef FW89_VIDEO_PCM_H
#define FW89_VIDEO_PCM_H

#include <stdbool.h>
#include <stdint.h>

#include <libavcodec/avcodec.h>

struct vpcm;

/* Whether a codec is decoded here. */
bool vpcm_supported(enum AVCodecID id);
/* NULL when the stream's codec isn't decoded here (or without memory). */
struct vpcm *vpcm_open(const AVCodecParameters *par);
void vpcm_close(struct vpcm *p);
/* Forget the stream's past: after a seek. */
void vpcm_flush(struct vpcm *p);
/* The output's channels (1 or 2) and rate; the rate is the stream's until the first block. */
int vpcm_channels(const struct vpcm *p);
uint32_t vpcm_rate(const struct vpcm *p);

/* A block of interleaved samples (frames of vpcm_channels() each) at rate; pts in the
   stream's time base, or AV_NOPTS_VALUE. */
typedef void (*vpcm_out)(void *ctx, const int16_t *pcm, int frames, uint32_t rate, int64_t pts);

/* Decodes one packet: 0, or a negative AVERROR for a packet the decoder refused. */
int vpcm_decode(struct vpcm *p, const AVPacket *pkt, vpcm_out out, void *ctx);

/* The mixdown of `in` channels of this layout to stereo, Q14 gains for the left and the right
   output (exposed for the tests). */
void vpcm_mix_gains(const AVChannelLayout *layout, int in, int16_t *left, int16_t *right);

#endif
