/* SPDX-License-Identifier: MIT */
/*
 * The video engine's memory estimate (doc/video.md, "Memory"): what FFmpeg's decoder will hold
 * for a stream, from its parameters and, for H.264, its sequence parameter sets, and the
 * engine's read-ahead sized to the stream.
 */
#ifndef FW89_VIDEO_MEMEST_H
#define FW89_VIDEO_MEMEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libavcodec/codec_id.h>

/* What the estimate uses from an H.264 sequence parameter set (7.3.2.1.1, E.1.1). */
struct vmem_sps {
	unsigned int profile, level, chroma; /* chroma_format_idc */
	bool constraint3;                    /* level 1b with level 11 */
	unsigned int mb_w, mb_h;             /* the frame, in macroblocks */
	unsigned int ref_frames;             /* max_num_ref_frames */
	unsigned int poc_type;
	bool restriction; /* bitstream_restriction_flag (false too when the VUI is cut short) */
	unsigned int reorder, max_dec_buf; /* max_num_reorder_frames, max_dec_frame_buffering */
};

/* One SPS NAL unit (its header byte first, emulation prevention bytes in): 0, or -1 when it
   isn't one FFmpeg would accept. */
int vmem_sps_parse(const uint8_t *nal, size_t len, struct vmem_sps *out);

/* The SPSs in avcC (ISO 14496-15) or Annex B data (extradata or packets), merged into the
   largest of each field: 1 found, 0 none, -1 one is malformed. */
int vmem_sps_find(const uint8_t *data, size_t len, struct vmem_sps *out);

/* The pictures FFmpeg's H.264 decoder and the engine hold at once at most: NULL sps for the
   worst case when there is no SPS or it is malformed. video_delay: the container's reorder
   depth (AVCodecParameters.video_delay), which FFmpeg starts from. */
unsigned int vmem_h264_pictures(const struct vmem_sps *sps, int video_delay);

/* The largest sps_max_dec_pic_buffering (H.265 7.4.3.2.1) of the HEVC SPSs in hvcC or Annex B
   data; 0 when there is none or it can't be read. */
unsigned int vmem_hevc_dpb(const uint8_t *data, size_t len);

struct vmem_stream {
	enum AVCodecID id;
	int w, h;     /* coded size */
	int lowres;   /* the decoder's reduction (not H.264) */
	int chroma_w; /* log2 of the chroma subsampling; -1 when the container doesn't say */
	int chroma_h;
	const struct vmem_sps *sps; /* H.264; NULL: none found, or malformed */
	int hevc_level;             /* HEVC's general_level_idc (30 x the level); 0 unknown */
	int hevc_dpb;               /* HEVC's sps_max_dec_pic_buffering; 0 unknown */
	int video_delay;
	uint32_t video_bps, audio_bps; /* 0 when unknown */
	uint32_t fps_x100;             /* 0 when unknown */
	bool sound;                    /* sound packets are queued */
	int screen_w, screen_h;
	bool vuy; /* the engine's two views hold VUY words (4 bytes a pixel), not RGB565 */
};

struct vmem_piece {
	size_t size;
	unsigned int n;
};

#define VMEM_PIECES 12

struct vmem {
	unsigned int pictures;
	size_t picture; /* one picture: its planes and per-macroblock tables */
	size_t decoder; /* the pictures and the decoder's own tables */
	size_t vq_max;  /* the read-ahead caps (packets and their overhead) */
	size_t aq_max;
	size_t buffers; /* the read-ahead, audiod's feed, the views and the rest */
	size_t total;   /* decoder + buffers, without the margin */
	/* The allocations a decoder of this stream makes, in the pieces they come in. */
	struct vmem_piece piece[VMEM_PIECES];
	unsigned int npieces;
};

/* The bytes a queued packet costs beyond its data: AVPacket, its buffer's reference and
   header, FFmpeg's padding, and the heap's own headers. */
#define VMEM_PKT_COST 256

/* Part of the buffers: libavformat's read buffer and packets in flight, the scaler, the sound's
   pending unit, the engine's own (its stack, its 128 KB of file windows, its queues). */
#define VMEM_REST (384 * 1024)

void vmem_estimate(const struct vmem_stream *in, size_t feed_cap, struct vmem *out);

/* Whether NEED more bytes can ever be free when a file opens, on a phone with HEAP bytes of heap
   that runs nothing else. */
bool vmem_ever_fits(size_t need, size_t heap);

#endif
