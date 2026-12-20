/* SPDX-License-Identifier: MIT */
/*
 * FW89's picture and recording encoders (D138, D140): baseline JPEG, 24-bit BMP, MPEG-4 Part 2
 * Simple Profile, H.264 Constrained Baseline and fragmented MP4. No allocation, no static
 * state: the caller supplies the work memory. Pictures come from a source that hands out row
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

/* --- Exif ----------------------------------------------------------------------------------- */

/* What a still's Exif says besides its size. A NULL or empty string, year 0 (date unknown) or
   has_offset false leaves the field out. */
struct enc_exif {
	const char *make, *model, *software;
	uint16_t year;
	uint8_t month, day, hour, minute, second; /* local time */
	bool has_offset;
	int16_t offset_min; /* local time minus UTC */
};

#define ENC_EXIF_MAX 512 /* the APP1 segment with strings of up to 40 characters each */

/* The APP1 Exif segment (marker included) of a width x height picture: IFD0 with Make, Model,
   Orientation 1, the resolution, Software and DateTime; the Exif IFD with the versions, the
   dates, OffsetTime*, ColorSpace sRGB and PixelX/YDimension. No thumbnail, no GPS. Returns its
   length, or 0 when it doesn't fit in cap. */
size_t enc_exif(
        const struct enc_exif *e, unsigned width, unsigned height, uint8_t *out, size_t cap);
/* enc_jpeg with exif (if not NULL) as an APP1 segment right after SOI, before the JFIF APP0.
   work as enc_jpeg_work. -EINVAL if the segment doesn't fit in ENC_EXIF_MAX. */
int enc_jpeg_exif(const struct enc_picture *im, unsigned quality, const struct enc_exif *exif,
        enc_write_fn write, void *ctx, void *work);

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

/* Work memory of an encoder for width x height pictures (multiples of 16): the state, two
   pictures (the reference and the one being coded) and one macroblock row of the source;
   2 x 115200 + about 20 KiB at 320 x 240. */
size_t enc_m4v_work(unsigned width, unsigned height);
int enc_m4v_init(void *work, unsigned width, unsigned height);
/* The visual object sequence, visual object and video object layer headers (Simple Profile @
   Level 3, H.263 quantisation, no resync markers): the MP4's decoder configuration. Returns the
   length, at most ENC_M4V_CONFIG_MAX. */
size_t enc_m4v_config(void *work, uint8_t *out);
/*
 * Codes im (the encoder's size) as one VOP into out: an I-VOP when key or before the first, else
 * a P-VOP predicted from the last VOP coded. qp 1..31; time_ms is the picture's time (only its
 * second and millisecond go into the VOP). Returns the length, or -ENOSPC when it doesn't fit
 * in cap: the reference is unchanged then, so the picture can be coded again (with a larger qp
 * or as a key frame).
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
