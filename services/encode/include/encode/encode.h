/* SPDX-License-Identifier: MIT */
/*
 * FW89's picture and recording encoders (D138, D140): baseline JPEG, 24-bit BMP, MPEG-4 Part 2
 * Simple Profile, H.264 Constrained Baseline, IMA ADPCM, fragmented MP4 and AVI. No allocation,
 * no static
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

/* Pictures are written in pieces of about this size. Each starts on a sector of the file and a
   cache line of the memory, so a card takes it in one command without a copy. */
#define ENC_PIECE  8192u
#define ENC_SECTOR 512u
#define ENC_ALIGN  32u

/* --- JPEG ----------------------------------------------------------------------------------- */

/* Work memory for enc_jpeg: the encoder's state and one 16-row strip. */
size_t enc_jpeg_work(const struct enc_picture *im);
/* A baseline JFIF, 4:2:0, quality 1..100 (the IJG scale of the standard's tables), written
   through write in pieces of ENC_PIECE bytes and a last shorter one. The first error of
   write is returned. */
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

/* Around entropy-coded data that a chip made (n bytes with the EOI marker, 4:2:0, the standard's
   Huffman tables for luma on every component): enc_jpeg_exif's headers. enc_jpeg_reciprocals has
   made that chip's divisors, 256 / divisor in zigzag order, for the same quality. */
void enc_jpeg_reciprocals(unsigned quality, uint8_t reciprocals[128]);
int enc_jpeg_wrap(unsigned width, unsigned height, unsigned quality, const struct enc_exif *exif,
        const uint8_t *data, size_t n, enc_write_fn write, void *ctx, void *work);
/* Work memory for enc_jpeg_wrap. */
size_t enc_jpeg_wrap_work(void);

/* A whole JPEG file that a chip made, with exif (if not NULL) as an APP1 segment after its SOI and
   without what follows its EOI marker. -EBADMSG when it has no SOI, frame header or EOI. Work as
   enc_jpeg_wrap. */
int enc_jpeg_tag(const struct enc_exif *exif, const uint8_t *data, size_t n, enc_write_fn write,
        void *ctx, void *work);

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
/* fast: NULL, or fast_size bytes, aligned to 8, that the CPU reads and writes without waiting
   (platform/fastmem.h). What every macroblock works in goes there as far as it fits (about 7.6 KiB
   for all of it); it is the encoder's until the last call with this work memory.
   -EINVAL for a size it can't code, -ENOMEM if PacketVideo's setup fails. */
int enc_m4v_init(void *work, void *fast, size_t fast_size, unsigned width, unsigned height);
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

/* --- IMA ADPCM ------------------------------------------------------------------------------ */

/* Mono blocks of WAVE_FORMAT_IMA_ADPCM (0x0011, "DVI ADPCM"): a 4-byte header (the first
   sample and the step index) and 504 more samples as 4-bit codes, 4:1. */
#define ENC_IMA_BLOCK         256
#define ENC_IMA_BLOCK_SAMPLES 505

struct enc_ima {
	int index; /* the step index, carried from block to block */
};

/* Codes ENC_IMA_BLOCK_SAMPLES samples into out (ENC_IMA_BLOCK bytes). */
void enc_ima_block(struct enc_ima *s, const int16_t *pcm, uint8_t *out);

/* --- AVI ------------------------------------------------------------------------------------ */

/*
 * An AVI writer for recordings (D140): Motion JPEG video (MJPG, every frame a baseline JPEG) and
 * optionally IMA ADPCM sound, at a constant frame rate. OpenDML (AVI 2.0)
 * indexes: a super index (indx) per stream in the header, and a standard index chunk (ix00,
 * ix01) at the start of each segment of up to ENC_AVI_SEGMENT_FRAMES frames or ENC_AVI_IX
 * chunks, reserved at its full size; RIFF AVIX extensions past ENC_AVI_RIFF_MAX, so a file can
 * pass 1 GiB. No idx1. The chunks go out through a buffer; at every sync point the buffer is
 * written, then the open segments' new index entries, the header's sizes and counts are
 * rewritten in place, so a file cut short plays, indexed, up to its last sync point.
 *
 * Variable frame rate: each picture comes with its duration and goes into the frame slot of its
 * start time (rounded) at the constant rate, so it is shown within half a frame of its time;
 * empty 00dc chunks (repeat the last picture) fill the slots up to its end's. A picture whose
 * start and end round to the same slot (shown for less than about half a frame) is dropped.
 */
#define ENC_AVI_SUPER          512  /* super index entries a stream: segments */
#define ENC_AVI_IX             1024 /* index entries a stream held in RAM */
#define ENC_AVI_SEGMENT_FRAMES 900  /* an index chunk at least every minute at 15 frames/s */
#define ENC_AVI_RIFF_MAX       (1000u * 1024u * 1024u)
#define ENC_AVI_FILE_MAX       (4000ull * 1024u * 1024u) /* FAT's 4 GiB, less a margin */

/* Rewrites n bytes at offset (the header); a negative errno stops the writer. */
typedef int (*enc_pwrite_fn)(void *ctx, const void *data, size_t n, uint64_t offset);

struct enc_avi_config {
	uint16_t width, height;
	uint16_t fps;      /* the constant rate */
	unsigned rate;     /* sound: IMA ADPCM mono at this rate; 0 for none */
	uint32_t riff_max; /* 0: ENC_AVI_RIFF_MAX (tests use less) */
};

struct enc_avi_index {
	bool open;
	uint32_t n, synced; /* entries; of them in the file */
	uint64_t at, base;  /* the index chunk; the offsets' base */
	/* The chunks' data: offset from base, size (bit 31: not a key frame). */
	uint32_t entry[ENC_AVI_IX][2];
};

struct enc_avi {
	struct enc_avi_config c;
	enc_write_fn write;
	enc_pwrite_fn pwrite;
	void *ctx;
	uint8_t *buf;
	size_t cap, used;
	uint64_t pos;   /* of the next byte, buffered ones included */
	uint64_t riff;  /* offset of the current RIFF chunk */
	uint64_t movi;  /* offset of the current movi list */
	uint64_t t;     /* the next picture's start, in ENC_MP4_VIDEO_TIMESCALE units */
	uint32_t slots; /* video frames (pictures and empty chunks) written */
	uint32_t first_riff_slots, blocks, pictures, dropped, syncs, max_chunk;
	unsigned streams;
	bool extended; /* in a RIFF AVIX */
	struct enc_avi_index ix[2];
	uint32_t supers[2];
	uint32_t field[16]; /* offsets of the header's fields that change */
	size_t header_len;
	uint8_t header[2048 + 2 * 16 * ENC_AVI_SUPER];
};

/* Writes the header. buf (cap bytes, at least 64 KiB) holds the chunks between writes. */
int enc_avi_begin(struct enc_avi *a, const struct enc_avi_config *c, enc_write_fn write,
        enc_pwrite_fn pwrite, void *ctx, uint8_t *buf, size_t cap);
/* A picture (one JPEG) lasting duration (ENC_MP4_VIDEO_TIMESCALE units). sync: a sync point
   comes first (the pictures before it are in the file then). -EFBIG past ENC_AVI_FILE_MAX or
   the super index's segments. */
int enc_avi_video(struct enc_avi *a, const void *data, size_t n, uint32_t duration, bool sync);
/* One ENC_IMA_BLOCK block of sound. */
int enc_avi_audio(struct enc_avi *a, const void *data, size_t n);
/* A sync point: the buffer written, the header up to date. */
int enc_avi_sync(struct enc_avi *a);
/* The empty slots up to the last picture's end, the last index chunks, a sync point. */
int enc_avi_end(struct enc_avi *a);

/* --- Recordings ----------------------------------------------------------------------------- */

/*
 * A recording (D140): pictures and sound muxed as they come, with each picture lasting until the
 * next one (a variable frame rate) and the sound lined up with the pictures by the times they
 * were captured. Two formats:
 *   ENC_REC_MP4: MPEG-4 Part 2 pictures and the caller's AAC encoder in fragmented MP4;
 *   ENC_REC_AVI: Motion JPEG pictures (enc_jpeg, no Exif) and IMA ADPCM sound (enc_ima) in AVI
 *                (enc_avi), at a constant fps with empty frames between the pictures.
 * Times are any one microsecond clock. The first picture starts the recording: sound from before
 * it (less the sound codec's delay) is dropped, a gap in the sound (a lost block) is filled with
 * silence, and sound that overlaps what was already taken is cut, so the sound never drifts from
 * the pictures by more than ENC_REC_SLACK_US. A key frame (MP4) or a sync point (AVI) at least
 * every key_ms ends a fragment: the stats' fragments count up, and the caller syncs the file.
 */
#define ENC_REC_SLACK_US 10000
#define ENC_REC_AAC_FRAME 1024

enum enc_rec_format {
	ENC_REC_MP4,
	ENC_REC_AVI,
};

struct enc_rec_config {
	uint8_t format;         /* enum enc_rec_format */
	uint16_t width, height; /* multiples of 16 */
	uint16_t fps;           /* MP4: the target, for the header; AVI: the constant rate */
	unsigned qp;            /* MP4: 1..31 */
	unsigned quality;       /* AVI: JPEG quality 1..100 */
	unsigned key_ms;        /* a key frame or sync point at least this often */
	/* Sound: rate 0 for none. MP4: aac codes ENC_REC_AAC_FRAME samples into out (cap bytes) and
	   returns the access unit's length, 0 while it fills its delay, or a negative errno. delay:
	   samples from the sound given to the codec to the decoder's output of it; that much sound
	   before the first picture goes in, so a decoder plays it in time with the pictures. AVI:
	   mono IMA ADPCM; the AAC fields are not used. */
	unsigned rate, channels;
	uint32_t audio_bitrate;
	const uint8_t *audio_config;
	size_t audio_config_len;
	int delay;
	long (*aac)(void *ctx, const int16_t *pcm, uint8_t *out, size_t cap);
	void *aac_ctx;
	enc_write_fn write;
	enc_pwrite_fn pwrite; /* AVI: rewrites the header */
	void *ctx;
	uint32_t riff_max; /* AVI: 0, or a smaller RIFF size for tests */
	void *fast;        /* MP4: enc_m4v_init's, the recording's until enc_rec_end */
	size_t fast_size;
};

struct enc_rec_stats {
	uint32_t pictures, keys, retries;
	uint32_t dropped; /* AVI: pictures shown too briefly for a frame slot */
	uint32_t sound_frames, silence, cut; /* AAC frames; samples filled in and cut */
	uint64_t bytes;                      /* written so far */
	uint32_t fragments;                  /* complete fragments written */
	uint64_t duration_us;                /* of the pictures so far */
};

struct enc_rec;

/* Work memory for a recording of c's format and size with a fragment buffer of fragment bytes
   (MP4: at least ENC_MP4_HEADER_MAX + 4096, the writer's, which holds the samples of one
   fragment; AVI: at least 64 KiB, the chunks between writes). */
size_t enc_rec_work(const struct enc_rec_config *c, size_t fragment);
/* Writes the file's header. *out points into work. */
int enc_rec_begin(struct enc_rec **out, const struct enc_rec_config *c, void *work, size_t size,
        size_t fragment);
/* A picture captured at t_us. The previous picture goes into the file with its duration. */
int enc_rec_picture(struct enc_rec *r, const struct enc_picture *im, uint64_t t_us);
/* The next picture has little in common with the last (a zoom step): it is coded on its own, which
   takes less time than looking for what it shares. It starts no fragment. */
void enc_rec_cut(struct enc_rec *r);
/* A block of n samples (channels interleaved) whose last sample was captured at t_us. Ignored
   before the first picture's time is known only when it is too early to keep. */
int enc_rec_sound(struct enc_rec *r, const int16_t *pcm, size_t n, uint64_t t_us);
/* The last picture, lasting until t_us, the sound up to then and the last fragment. The file
   is complete afterwards; the work memory is free. */
int enc_rec_end(struct enc_rec *r, uint64_t t_us);
void enc_rec_get_stats(const struct enc_rec *r, struct enc_rec_stats *out);
