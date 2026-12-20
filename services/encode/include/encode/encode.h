/* SPDX-License-Identifier: MIT */
/*
 * FW89's picture and recording encoders (D138, D140): baseline JPEG, 24-bit BMP, MPEG-4 Part 2
 * Simple Profile, H.264 Constrained Baseline and fragmented MP4. No allocation, no static
 * state: the caller supplies the work memory (enc_m4v_init alone uses a static pointer while it
 * runs, so two of them must not run at once). Pictures come from a source that hands out row
 * pairs, such as the camera's frames (platform/camera.h).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A width x height picture, 4:2:0 (width and height even). pair(ctx, p, ...) fills rows 2p and
   2p + 1 (width samples each) and their chroma (width / 2 samples each). */
struct enc_picture {
	unsigned width, height;
	void (*pair)(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr);
	void *ctx;
};

/* Receives the output; a non-zero return (a negative errno) stops the encoder, which returns it. */
typedef int (*enc_write_fn)(void *ctx, const void *data, size_t n);

/* --- JPEG ----------------------------------------------------------------------------------- */

/* Work memory for enc_jpeg: the encoder's state and one 16-row strip. */
size_t enc_jpeg_work(const struct enc_picture *im);
/* A baseline JFIF, 4:2:0, quality 1..100 (the IJG scale of the standard's tables), written
   through write in pieces of at most 1 KiB. The first error of write is returned. */
int enc_jpeg(
        const struct enc_picture *im, unsigned quality, enc_write_fn write, void *ctx, void *work);

/* --- BMP ------------------------------------------------------------------------------------ */

#define ENC_BMP_HEADER 54

/* Work memory for enc_bmp: two rows of BGR and one row pair's samples. */
size_t enc_bmp_work(const struct enc_picture *im);
/* The file's length. */
size_t enc_bmp_size(const struct enc_picture *im);
/* A 24-bit bottom-up BMP (BITMAPINFOHEADER, rows padded to 4 bytes), written through write: the
   header, then two rows at a time from the bottom. The first error of write is returned. */
int enc_bmp(const struct enc_picture *im, enc_write_fn write, void *ctx, void *work);

/* --- MPEG-4 Part 2 video ------------------------------------------------------------------- */

#define ENC_M4V_CONFIG_MAX      32
#define ENC_M4V_TIME_RESOLUTION 1000 /* vop_time_increment units a second */

struct enc_m4v_stats {
	uint16_t intra, inter, skipped; /* macroblocks */
	uint32_t bytes;
	uint8_t qp;
	bool key;
};

/* Work memory of an encoder for width x height pictures (multiples of 16, at most CIF's 396
   macroblocks): PacketVideo's encoder (third_party/codecs/pvm4venc) with its two padded pictures
   and tables, and the picture being coded: 216 KiB at 176 x 144, 496 KiB at 320 x 240. */
size_t enc_m4v_work(unsigned width, unsigned height);
/* -EINVAL for a size it can't code, -ENOMEM if PacketVideo's setup fails. */
int enc_m4v_init(void *work, unsigned width, unsigned height);
/* The visual object sequence, visual object and video object layer headers (Simple Profile @
   Level 3, H.263 quantisation, no resync markers): the MP4's decoder configuration. Returns the
   length, at most ENC_M4V_CONFIG_MAX. */
size_t enc_m4v_config(void *work, uint8_t *out);
/*
 * Codes im (the encoder's size) as one VOP into out: an I-VOP when key, before the first or
 * after -ENOSPC, else a P-VOP predicted from the last VOP coded. qp 1..31; time_ms is the
 * picture's time (only its second and millisecond go into the VOP). A time closer to the last
 * VOP's than a step of the encoder's frame-rate grid (9 ms at 176 x 144, 26 ms at 320 x 240, at
 * most 34 ms) is moved up to that step. Returns the length, or -ENOSPC when it doesn't fit in
 * cap: the picture can be coded again (with a larger qp), and that VOP is an I-VOP, so the
 * stream stays decodable whatever was kept of the failed one.
 */
long enc_m4v_vop(void *work, const struct enc_picture *im, uint32_t time_ms, bool key, unsigned qp,
        uint8_t *out, size_t cap, struct enc_m4v_stats *stats);
/* The last VOP as the decoder reconstructs it: planar Y, Cb and Cr (for tests). */
void enc_m4v_reference(void *work, uint8_t **y, uint8_t **cb, uint8_t **cr);

/* --- H.264 video -------------------------------------------------------------------------- */

#define ENC_H264_CONFIG_MAX 112 /* the avcC record */

/* Work memory of an H.264 Constrained Baseline encoder (minih264e) for width x height pictures
   (multiples of 16); 0 for a size it can't code. 153 KiB at 176 x 144, 432 at 320 x 240. */
size_t enc_h264_work(unsigned width, unsigned height);
int enc_h264_init(void *work, unsigned width, unsigned height);
/* The AVCDecoderConfigurationRecord (an MP4's avcC) for the stream so far: 0 before the first
   frame. */
size_t enc_h264_config(void *work, uint8_t *out);
/*
 * Codes im (the encoder's size) as one access unit of 4-byte length-prefixed NAL units: an IDR
 * picture when key or before the first, else a P picture. qp 10..51; speed 0 (best) .. 10
 * (fastest). Returns the length, or -ENOSPC when it doesn't fit in cap; the picture is lost
 * then and the next one is coded as a key frame.
 */
long enc_h264_frame(void *work, const struct enc_picture *im, bool key, unsigned qp, unsigned speed,
        uint8_t *out, size_t cap);

/* --- Fragmented MP4 ------------------------------------------------------------------------- */

#define ENC_MP4_VIDEO_TIMESCALE  90000
#define ENC_MP4_FRAGMENT_SAMPLES 64
#define ENC_MP4_HEADER_MAX       2048

struct enc_mp4_config {
	uint16_t width, height, fps;
	uint32_t video_bitrate; /* bits a second, for esds */
	/* MPEG-4 Part 2: VOS, VO and VOL headers; H.264 (avc): the avcC record. At most 112 bytes. */
	const uint8_t *video_config;
	size_t video_config_len;
	bool audio; /* an AAC track */
	uint32_t sample_rate, audio_bitrate;
	uint16_t channels;
	const uint8_t *audio_config; /* AudioSpecificConfig (at most 16 bytes) */
	size_t audio_config_len;
	bool avc; /* the video is H.264 (avc1), else MPEG-4 Part 2 (mp4v) */
};

struct enc_mp4_sample {
	uint32_t size, duration;
	bool key;
};

struct enc_mp4 {
	struct enc_mp4_config config;
	enc_write_fn write;
	void *ctx;
	uint8_t *buf;
	size_t cap, audio_cap, used, bytes[2];
	unsigned count[2];
	uint32_t sequence;
	uint64_t decode_time[2], written;
	bool written_key;
	struct enc_mp4_sample samples[2][ENC_MP4_FRAGMENT_SAMPLES];
};

/* Writes ftyp and moov. buf (cap bytes, at least ENC_MP4_HEADER_MAX + 4096) holds one
   fragment: the video's samples, an eighth of it the sound's. */
int enc_mp4_begin(struct enc_mp4 *m, const struct enc_mp4_config *c, enc_write_fn write, void *ctx,
        uint8_t *buf, size_t cap);
/* A video sample (one VOP or access unit); duration in ENC_MP4_VIDEO_TIMESCALE units. A key frame
   starts a new fragment; the first sample must be one. */
int enc_mp4_video(struct enc_mp4 *m, const void *data, size_t n, uint32_t duration, bool key);
/* A sound sample (one raw AAC frame); duration in samples. */
int enc_mp4_audio(struct enc_mp4 *m, const void *data, size_t n, uint32_t duration);
/* Writes the samples held as one moof + mdat (also at the end of a recording). */
int enc_mp4_flush(struct enc_mp4 *m);

/* --- Recordings ----------------------------------------------------------------------------- */

/*
 * A recording (D140): pictures through the MPEG-4 Part 2 encoder and sound through the caller's
 * AAC encoder, muxed into fragmented MP4 as they come, with each picture lasting until the next
 * one (a variable frame rate) and the sound lined up with the pictures by the times they were
 * captured. Times are any one microsecond clock. The first picture starts the recording: sound
 * from before it (less the sound codec's delay) is dropped, a gap in the sound (a lost block) is
 * filled with silence, and sound that overlaps what was already taken is cut, so the sound never
 * drifts from the pictures by more than ENC_REC_SLACK_US.
 */
#define ENC_REC_SLACK_US 10000
#define ENC_REC_AAC_FRAME 1024

struct enc_rec_config {
	uint16_t width, height; /* multiples of 16 */
	uint16_t fps;           /* the target, for the MP4's header */
	unsigned qp;            /* 1..31 */
	unsigned key_ms;        /* a key frame at least this often */
	/* Sound: rate 0 for none. aac codes ENC_REC_AAC_FRAME samples into out (cap bytes) and returns
	   the access unit's length, 0 while it fills its delay, or a negative errno. delay: samples
	   from the sound given to the codec to the decoder's output of it; that much sound before the
	   first picture goes in, so a decoder plays it in time with the pictures. */
	unsigned rate, channels;
	uint32_t audio_bitrate;
	const uint8_t *audio_config;
	size_t audio_config_len;
	int delay;
	long (*aac)(void *ctx, const int16_t *pcm, uint8_t *out, size_t cap);
	void *aac_ctx;
	enc_write_fn write;
	void *ctx;
};

struct enc_rec_stats {
	uint32_t pictures, keys, retries;
	uint32_t sound_frames, silence, cut; /* AAC frames; samples filled in and cut */
	uint64_t bytes;                      /* written so far */
	uint32_t fragments;                  /* complete fragments written */
	uint64_t duration_us;                /* of the pictures so far */
};

struct enc_rec;

/* Work memory for a recording of width x height with a fragment buffer of fragment bytes (at
   least ENC_MP4_HEADER_MAX + 4096: the MP4 writer's, which holds the samples of one
   fragment). */
size_t enc_rec_work(unsigned width, unsigned height, size_t fragment);
/* Writes the MP4's header. *out points into work. */
int enc_rec_begin(struct enc_rec **out, const struct enc_rec_config *c, void *work, size_t size,
        size_t fragment);
/* A picture captured at t_us. The previous picture goes into the file with its duration. */
int enc_rec_picture(struct enc_rec *r, const struct enc_picture *im, uint64_t t_us);
/* A block of n samples (channels interleaved) whose last sample was captured at t_us. Ignored
   before the first picture's time is known only when it is too early to keep. */
int enc_rec_sound(struct enc_rec *r, const int16_t *pcm, size_t n, uint64_t t_us);
/* The last picture, lasting until t_us, the sound up to then and the last fragment. The file
   is complete afterwards; the work memory is free. */
int enc_rec_end(struct enc_rec *r, uint64_t t_us);
void enc_rec_get_stats(const struct enc_rec *r, struct enc_rec_stats *out);
