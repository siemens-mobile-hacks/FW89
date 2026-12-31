/* SPDX-License-Identifier: MIT */
/*
 * The memory estimate (memest.h, doc/video.md "Memory"). The sizes follow FFmpeg 9.1's
 * allocations (third_party/ffmpeg): the frame pool of libavcodec/get_buffer.c with
 * avcodec_align_dimensions2's padding, H.264's per-picture tables (h264_slice.c,
 * init_table_pools) and MPEG-4/H.263's (mpegvideo.c, ff_mpv_init_context_frame).
 */
#include <stdlib.h>
#include <string.h>

#include "memest.h"

#define STRIDE_ALIGN 8    /* libavcodec/internal.h without SIMD (both builds) */
#define POOL_EXTRA   23   /* get_buffer.c: 16 + STRIDE_ALIGN - 1 per plane */
#define PIC_SMALL    1024 /* a picture's small allocations: AVBuffer, pool entries, refstructs */
#define VQ_SECONDS   3
#define VQ_FLOOR     (384 * 1024)
#define VQ_CAP       (1536 * 1024)
#define AQ_SECONDS   4
#define AQ_FLOOR     (64 * 1024)
#define AQ_CAP       (256 * 1024)
#define H264_WORST   10 /* pictures without a usable SPS (the earlier estimate) */
/* The decoders' own memory beyond their pictures, from their allocations (measured on the
   64-bit host, test/host/video/test_memory.py, which only makes them larger):
   H.264: the H264Context (284 KB), the slice context (53 KB), two SPSs (36 KB each) and two
   PPSs (174 KB each: the dequantisation tables for every QP up to 14 bits; an in-band PPS
   replaces the old one while it is in use), and ff_h264_alloc_tables' and the error
   concealment's per-macroblock tables. */
#define H264_CTX    (820 * 1024)
#define H264_CTX_MB 192
#define MPV_CTX     (32 * 1024)
#define MPV_CTX_MB  48
#define MJPEG_CTX   (64 * 1024)
#define SPS_MAX     2048 /* bytes of an SPS read: the syntax needs far fewer */
/* HEVC (hevc/hevcdec.c hls_slice_data's tables, hevc/ps.c's): the context and its local
   context, the parameter sets, and per pixel the deblocking strengths, the SAO lines, the
   intra modes and the 8 x 8 and 4 x 4 maps; per picture the motion field (12 bytes for each
   4 x 4 block). */
#define HEVC_CTX     (256 * 1024) /* 119 KB held after the open (host, test_memory.py) */
#define HEVC_CTX_PX  4
/* Theora (vp3.c): the stream's 80 Huffman tables as VLCs, and per pixel the fragment and
   coefficient arrays. */
#define THEORA_CTX    (1280 * 1024)
#define THEORA_CTX_PX 2
#define HEVC_WORST   18 /* pictures without a level: the largest DPB, the decoded, the engine's */

/* --- Bits ----------------------------------------------------------------------------------- */

struct bits {
	const uint8_t *p;
	size_t n, at; /* in bits */
	bool err;
};

static unsigned int u(struct bits *b, int n) {
	unsigned int v = 0;

	while (n--) {
		if (b->at >= b->n) {
			b->err = true;
			return 0;
		}
		v = v << 1 | ((b->p[b->at >> 3] >> (7 - (b->at & 7))) & 1);
		b->at++;
	}
	return v;
}

static uint32_t ue(struct bits *b) {
	int zeros = 0;

	while (!u(b, 1)) {
		if (b->err || ++zeros > 31) {
			b->err = true;
			return 0;
		}
	}
	if (!zeros)
		return 0;
	return (uint32_t)((1ull << zeros) - 1 + u(b, zeros));
}

static int64_t se(struct bits *b) {
	uint32_t k = ue(b);

	return k & 1 ? (int64_t)(k / 2 + 1) : -(int64_t)(k / 2);
}

static size_t bits_left(const struct bits *b) {
	return b->at < b->n ? b->n - b->at : 0;
}

/* --- SPS ------------------------------------------------------------------------------------ */

static bool scaling_lists(struct bits *b, unsigned int chroma) {
	for (int i = 0; i < (chroma == 3 ? 12 : 8); i++) {
		if (!u(b, 1))
			continue;
		int size = i < 6 ? 16 : 64, last = 8, next = 8;
		for (int j = 0; j < size && next; j++) {
			int64_t d = se(b);
			if (d < -128 || d > 127)
				return false;
			next = (int)((last + d + 256) % 256);
			if (next)
				last = next;
		}
	}
	return !b->err;
}

static bool hrd(struct bits *b) {
	uint32_t cpb = ue(b) + 1;

	if (cpb > 32)
		return false;
	u(b, 8);
	for (uint32_t i = 0; i < cpb; i++) {
		ue(b);
		ue(b);
		u(b, 1);
	}
	u(b, 20);
	return !b->err;
}

/* E.1.1 as FFmpeg reads it (h264_ps.c, decode_vui_parameters): false only where FFmpeg drops
   the SPS; a VUI cut short before bitstream_restriction leaves the restriction out. */
static bool vui(struct bits *b, struct vmem_sps *s) {
	if (u(b, 1) && u(b, 8) == 255) /* aspect_ratio_info_present, aspect_ratio_idc */
		u(b, 32);
	if (u(b, 1)) /* overscan_info_present */
		u(b, 1);
	if (u(b, 1)) { /* video_signal_type_present */
		u(b, 4);
		if (u(b, 1))
			u(b, 24);
	}
	if (u(b, 1)) { /* chroma_loc_info_present */
		ue(b);
		ue(b);
	}
	if (b->err)
		return true;
	if (bits_left(b) && (b->p[b->at >> 3] >> (7 - (b->at & 7)) & 1) && bits_left(b) < 10)
		return true;
	if (u(b, 1)) /* timing_info_present */
		u(b, 65);
	/* HRD parameters cut short keep the SPS; a CPB count past 32 drops it. */
	bool nal = u(b, 1);
	if (nal && !hrd(b))
		return b->err;
	bool vcl = u(b, 1);
	if (vcl && !hrd(b))
		return b->err;
	if (nal || vcl)
		u(b, 1);
	u(b, 1); /* pic_struct_present */
	if (b->err || !bits_left(b))
		return true;
	if (!u(b, 1))
		return true;
	u(b, 1);
	for (int i = 0; i < 4; i++)
		ue(b);
	uint32_t reorder = ue(b), dec_buf = ue(b);
	if (b->err)
		return true;
	if (reorder > 16)
		return false;
	s->restriction = true;
	s->reorder = reorder;
	s->max_dec_buf = dec_buf;
	return true;
}

static bool high_profile(unsigned int p) {
	static const uint8_t high[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};

	for (size_t i = 0; i < sizeof(high); i++)
		if (p == high[i])
			return true;
	return false;
}

static int sps_rbsp(struct bits *b, struct vmem_sps *s) {
	memset(s, 0, sizeof(*s));
	s->chroma = 1;
	if ((u(b, 8) & 0x1F) != 7)
		return -1;
	s->profile = u(b, 8);
	s->constraint3 = (u(b, 8) >> 4) & 1;
	s->level = u(b, 8);
	if (ue(b) > 31)
		return -1;
	if (high_profile(s->profile)) {
		s->chroma = ue(b);
		if (s->chroma > 3 || (s->chroma == 3 && u(b, 1)))
			return -1;
		uint32_t luma = ue(b), chroma = ue(b);
		if (luma != chroma || luma > 6)
			return -1;
		u(b, 1);
		if (u(b, 1) && !scaling_lists(b, s->chroma))
			return -1;
	}
	if (ue(b) > 12) /* log2_max_frame_num_minus4 */
		return -1;
	s->poc_type = ue(b);
	if (s->poc_type == 0) {
		if (ue(b) > 12)
			return -1;
	} else if (s->poc_type == 1) {
		u(b, 1);
		se(b);
		se(b);
		uint32_t cycle = ue(b);
		if (cycle >= 256)
			return -1;
		for (uint32_t i = 0; i < cycle && !b->err; i++)
			se(b);
	} else if (s->poc_type != 2)
		return -1;
	s->ref_frames = ue(b);
	if (s->ref_frames > 16)
		return -1;
	u(b, 1);
	uint32_t w = ue(b) + 1, h = ue(b) + 1;
	bool frame_mbs_only = u(b, 1);
	if (!frame_mbs_only)
		u(b, 1);
	u(b, 1);
	if (u(b, 1))
		for (int i = 0; i < 4; i++)
			ue(b);
	if (b->err || w > 1024 || h > 512)
		return -1;
	s->mb_w = w;
	s->mb_h = h * (frame_mbs_only ? 1 : 2);
	if (u(b, 1) && !vui(b, s))
		return -1;
	return 0;
}

/* The NAL unit without its emulation prevention bytes, at most SPS_MAX of it; NULL without
   memory. */
static uint8_t *unescape(const uint8_t *nal, size_t len, size_t *n) {
	if (len > SPS_MAX)
		len = SPS_MAX;
	uint8_t *rbsp = malloc(len ? len : 1);
	int zeros = 0;

	*n = 0;
	if (!rbsp)
		return NULL;
	for (size_t i = 0; i < len; i++) {
		if (zeros >= 2 && nal[i] == 3) {
			zeros = 0;
			continue;
		}
		zeros = nal[i] ? 0 : zeros + 1;
		rbsp[(*n)++] = nal[i];
	}
	return rbsp;
}

int vmem_sps_parse(const uint8_t *nal, size_t len, struct vmem_sps *out) {
	size_t n;
	uint8_t *rbsp = unescape(nal, len, &n);

	if (!rbsp)
		return -1;
	struct bits b = {rbsp, n * 8, 0, false};
	int r = sps_rbsp(&b, out);
	free(rbsp);
	return r;
}

/* --- HEVC SPS ------------------------------------------------------------------------------- */

/* 7.3.2.2.1 up to the sub-layer ordering info: sps_max_dec_pic_buffering_minus1 + 1 of the
   highest sub-layer, or 0. */
static unsigned int hevc_sps_dpb(const uint8_t *nal, size_t len) {
	size_t n;
	uint8_t *rbsp = unescape(nal, len, &n);

	if (!rbsp)
		return 0;
	struct bits b = {rbsp, n * 8, 0, false};
	unsigned int dpb = 0;

	u(&b, 16); /* nal_unit_header */
	u(&b, 4);
	unsigned int sub = u(&b, 3);
	u(&b, 1);
	u(&b, 96); /* general profile, tier and level */
	bool prof[8] = {false}, lev[8] = {false};
	for (unsigned int i = 0; i < sub; i++) {
		prof[i] = u(&b, 1);
		lev[i] = u(&b, 1);
	}
	if (sub > 0)
		u(&b, 2 * (8 - (int)sub));
	for (unsigned int i = 0; i < sub; i++)
		u(&b, (prof[i] ? 88 : 0) + (lev[i] ? 8 : 0));
	ue(&b); /* sps_seq_parameter_set_id */
	if (ue(&b) == 3)
		u(&b, 1);
	ue(&b);
	ue(&b);
	if (u(&b, 1))
		for (int i = 0; i < 4; i++)
			ue(&b);
	ue(&b);
	ue(&b);
	ue(&b);
	bool all = u(&b, 1);
	for (unsigned int i = all ? 0 : sub; i <= sub; i++) {
		uint32_t d = ue(&b) + 1;
		ue(&b);
		ue(&b);
		if (d > dpb)
			dpb = d;
	}
	free(rbsp);
	return b.err || dpb > 16 ? 0 : dpb;
}

static unsigned int hevc_take(const uint8_t *nal, size_t len, unsigned int dpb) {
	if (len < 3 || ((nal[0] >> 1) & 0x3F) != 33)
		return dpb;
	unsigned int d = hevc_sps_dpb(nal, len);
	return d > dpb ? d : dpb;
}

unsigned int vmem_hevc_dpb(const uint8_t *d, size_t len) {
	unsigned int dpb = 0;

	if (!d)
		return 0;
	if (len >= 23 && d[0] == 1) {
		size_t at = 23;
		unsigned int arrays = d[22];
		for (unsigned int a = 0; a < arrays; a++) {
			if (at + 3 > len)
				return 0;
			unsigned int nalus = (unsigned int)d[at + 1] << 8 | d[at + 2];
			at += 3;
			for (unsigned int i = 0; i < nalus; i++) {
				if (at + 2 > len)
					return 0;
				size_t l = (size_t)d[at] << 8 | d[at + 1];
				at += 2;
				if (at + l > len)
					return 0;
				dpb = hevc_take(d + at, l, dpb);
				at += l;
			}
		}
		return dpb;
	}
	size_t i = 0;
	while (i + 3 <= len) {
		if (d[i] || d[i + 1] || d[i + 2] != 1) {
			i++;
			continue;
		}
		size_t start = i + 3, end = start;
		while (end + 3 <= len && !(d[end] == 0 && d[end + 1] == 0 && d[end + 2] <= 1))
			end++;
		if (end + 3 > len)
			end = len;
		dpb = hevc_take(d + start, end - start, dpb);
		i = end;
	}
	return dpb;
}

static void merge(struct vmem_sps *into, const struct vmem_sps *s, bool first) {
	if (first) {
		*into = *s;
		return;
	}
#define MAX_OF(f) into->f = s->f > into->f ? s->f : into->f
	MAX_OF(level);
	MAX_OF(chroma);
	MAX_OF(mb_w);
	MAX_OF(mb_h);
	MAX_OF(ref_frames);
	MAX_OF(reorder);
	MAX_OF(max_dec_buf);
#undef MAX_OF
	into->restriction = into->restriction && s->restriction;
	if (s->poc_type != 2)
		into->poc_type = s->poc_type;
}

static int take(const uint8_t *nal, size_t len, struct vmem_sps *out, int *found) {
	struct vmem_sps s;

	if (!len || (nal[0] & 0x1F) != 7)
		return 0;
	if (vmem_sps_parse(nal, len, &s) < 0)
		return -1;
	merge(out, &s, !*found);
	*found = 1;
	return 0;
}

int vmem_sps_find(const uint8_t *d, size_t len, struct vmem_sps *out) {
	int found = 0;

	if (!d)
		return 0;
	if (len >= 7 && d[0] == 1) {
		size_t at = 6;
		unsigned int n = d[5] & 0x1F;
		for (unsigned int i = 0; i < n; i++) {
			if (at + 2 > len)
				return -1;
			size_t l = (size_t)d[at] << 8 | d[at + 1];
			at += 2;
			if (at + l > len || take(d + at, l, out, &found) < 0)
				return -1;
			at += l;
		}
		return found;
	}
	/* Annex B: NAL units after 00 00 01 start codes. */
	size_t i = 0;
	while (i + 3 <= len) {
		if (d[i] || d[i + 1] || d[i + 2] != 1) {
			i++;
			continue;
		}
		size_t start = i + 3, end = start;
		while (end + 3 <= len && !(d[end] == 0 && d[end + 1] == 0 && d[end + 2] <= 1))
			end++;
		if (end + 3 > len)
			end = len;
		if (take(d + start, end - start, out, &found) < 0)
			return -1;
		i = end;
	}
	return found;
}

/* --- Pictures ------------------------------------------------------------------------------- */

static unsigned int level_dpb_frames(const struct vmem_sps *s) {
	/* MaxDpbMbs (A.3.1, table A-1); FFmpeg's level_max_dpb_mbs */
	static const uint32_t dpb[][2] = {{9, 396}, {10, 396}, {11, 900}, {12, 2376}, {13, 2376},
	        {20, 2376}, {21, 4752}, {22, 8100}, {30, 8100}, {31, 18000}, {32, 20480}, {40, 32768},
	        {41, 32768}, {42, 34816}, {50, 110400}, {51, 184320}, {52, 184320}};
	uint32_t mbs = s->mb_w * s->mb_h;

	for (size_t i = 0; i < sizeof(dpb) / sizeof(dpb[0]); i++)
		if (dpb[i][0] == s->level && mbs) {
			uint32_t f = (s->level == 11 && s->constraint3 ? 396 : dpb[i][1]) / mbs;
			return f < 16 ? f : 16;
		}
	return 16;
}

/*
 * FFmpeg's H.264 decoder (h264_slice.c, h264_refs.c, h264_picture.c) allocates a picture in
 * h264_frame_start while it still holds its DPB:
 *  - the reference frames, at most max(max_num_ref_frames, 1) (the sliding window and the
 *    check in ff_h264_execute_ref_pic_marking; at an IDR the one kept for error concealment
 *    is one of them);
 *  - the pictures waiting to be output, has_b_frames of them: it starts at the container's
 *    video_delay and rises to max_num_reorder_frames with a bitstream restriction, or, without
 *    one, as far as the order of the pictures shows (h264_select_output_frame), 1 at most
 *    for pic_order_cnt_type 2, whose order is the decoding order.
 * The two overlap; together they are what the stream's DPB holds: max_dec_frame_buffering
 * with a bitstream restriction, else the level's MaxDpbMbs over the picture's size (A.3.1),
 * plus what FFmpeg delays beyond the stream's reorder depth. Beyond the DPB, FFmpeg holds the
 * previous picture in h->cur_pic until after the allocation, the engine holds the last
 * picture shown (it releases each frame after showing it, so a dropped one is the previous
 * picture), and there is the new one.
 */
unsigned int vmem_h264_pictures(const struct vmem_sps *s, int video_delay) {
	if (!s)
		return H264_WORST;
	unsigned int refs = s->ref_frames ? s->ref_frames : 1, wait, dpb;
	unsigned int delay = video_delay > 0 ? (video_delay > 16 ? 16 : (unsigned int)video_delay) : 0;

	if (s->restriction) {
		wait = s->reorder > delay ? s->reorder : delay;
		dpb = s->max_dec_buf > refs ? s->max_dec_buf : refs;
		dpb += wait - s->reorder;
	} else if (s->poc_type == 2) {
		wait = delay > 1 ? delay : 1;
		dpb = refs + wait;
	} else {
		dpb = level_dpb_frames(s);
		wait = dpb > 15 ? 15 : dpb;
		wait = delay > wait ? delay : wait;
		dpb = dpb > refs ? dpb : refs;
	}
	if (dpb < wait)
		dpb = wait;
	if (dpb > refs + wait)
		dpb = refs + wait;
	return dpb + 3;
}

static size_t ceil_shift(size_t x, int s) {
	return (x + (1u << s) - 1) >> s;
}

static size_t align_up(size_t x, size_t a) {
	return (x + a - 1) / a * a;
}

/* get_buffer.c, update_frame_pool, for a planar YUV picture of w x h. */
static size_t planes(int w, int h, int cx, int cy, bool extra, size_t out[3]) {
	size_t W = align_up((size_t)w, 16), H = align_up((size_t)h, 32), l0, l1;

	if (extra) {
		H += 2;
		if (W < 32)
			W = 32;
	}
	do {
		l0 = W;
		l1 = ceil_shift(W, cx);
		W += W & ~(W - 1);
	} while (l0 % STRIDE_ALIGN || l1 % STRIDE_ALIGN);
	out[0] = l0 * H + POOL_EXTRA;
	out[1] = out[2] = l1 * ceil_shift(H, cy) + POOL_EXTRA;
	return l0;
}

static bool mpegvideo(enum AVCodecID id) {
	return id == AV_CODEC_ID_MPEG4 || id == AV_CODEC_ID_H263 || id == AV_CODEC_ID_H263P ||
	       id == AV_CODEC_ID_FLV1 || id == AV_CODEC_ID_MSMPEG4V1 || id == AV_CODEC_ID_MSMPEG4V2 ||
	       id == AV_CODEC_ID_MSMPEG4V3 || id == AV_CODEC_ID_MPEG1VIDEO ||
	       id == AV_CODEC_ID_MPEG2VIDEO;
}

/* HEVC's maxDpbSize (A.4.2) for the level's MaxLumaPs, the decoded picture and the engine's. */
static unsigned int hevc_pictures(int level, size_t px) {
	static const struct {
		int level;
		uint32_t max_luma_ps;
	} t[] = {{30, 36864}, {60, 122880}, {63, 245760}, {90, 552960}, {93, 983040},
	        {123, 2228224}, {153, 8912896}, {186, 35651584}};
	uint32_t ps = 0;

	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (level > 0 && level <= t[i].level) {
			ps = t[i].max_luma_ps;
			break;
		}
	if (!ps)
		return HEVC_WORST;
	unsigned int dpb = px <= ps / 4 ? 16 : px <= ps / 2 ? 12 : px <= ps / 4 * 3 ? 8 : 6;
	return dpb + 2;
}

static void add(struct vmem *m, size_t size, unsigned int n) {
	if (!size || !n)
		return;
	for (unsigned int i = 0; i < m->npieces; i++)
		if (m->piece[i].size == size) {
			m->piece[i].n += n;
			return;
		}
	if (m->npieces < VMEM_PIECES)
		m->piece[m->npieces++] = (struct vmem_piece){size, n};
	else
		m->piece[VMEM_PIECES - 1].size += size * n; /* not reached: at most 11 kinds */
}

static size_t clamp(uint64_t x, size_t lo, size_t hi) {
	return x < lo ? lo : x > hi ? hi : (size_t)x;
}

void vmem_estimate(const struct vmem_stream *in, size_t feed_cap, struct vmem *m) {
	int lr = in->id == AV_CODEC_ID_H264 ? 0 : in->lowres;
	int cx = in->chroma_w, cy = in->chroma_h;
	int w = in->w, h = in->h;
	size_t mb_w = ((size_t)w + 15) / 16, mb_h = ((size_t)h + 15) / 16, pl[3], side = 0;
	size_t ctx;
	bool extra = lr > 0;

	memset(m, 0, sizeof(*m));
	if (in->id == AV_CODEC_ID_H264) {
		if (in->sps) {
			mb_w = in->sps->mb_w > mb_w ? in->sps->mb_w : mb_w;
			mb_h = in->sps->mb_h > mb_h ? in->sps->mb_h : mb_h;
			cx = in->sps->chroma == 3 ? 0 : 1;
			cy = in->sps->chroma == 1 ? 1 : 0;
		} else if (cx < 0)
			cx = cy = 1;
		w = (int)mb_w * 16;
		h = (int)mb_h * 16;
		extra = true;
	} else if (cx < 0) {
		/* MJPEG from cameras is mostly 4:2:2; the others are 4:2:0. */
		cx = 1;
		cy = in->id == AV_CODEC_ID_MJPEG ? 0 : 1;
	}
	if (in->id == AV_CODEC_ID_VP6 || in->id == AV_CODEC_ID_VP6F || in->id == AV_CODEC_ID_VP6A ||
	        in->id == AV_CODEC_ID_THEORA || in->id == AV_CODEC_ID_HEVC)
		extra = true;
	size_t pl_linesize = planes(
	        (int)ceil_shift((size_t)w, lr), (int)ceil_shift((size_t)h, lr), cx, cy, extra, pl);

	if (in->id == AV_CODEC_ID_H264) {
		size_t stride = mb_w + 1, big = stride * (mb_h + 1) + 1;
		size_t b4 = (4 * mb_w + 1) * mb_h * 4;
		m->pictures = vmem_h264_pictures(in->sps, in->video_delay);
		add(m, big + stride, m->pictures);          /* qscale_table */
		add(m, (big + stride) * 4, m->pictures);    /* mb_type */
		add(m, 2 * (b4 + 4) * 2, m->pictures * 2);  /* motion_val, both lists */
		add(m, 4 * stride * mb_h, m->pictures * 2); /* ref_index */
		side = big + stride + (big + stride) * 4 + 2 * (2 * (b4 + 4) * 2) + 2 * 4 * stride * mb_h;
		ctx = H264_CTX + H264_CTX_MB * mb_w * mb_h;
	} else if (in->id == AV_CODEC_ID_HEVC) {
		/* 64 x 64 coding tree blocks at most: the tables cover whole ones */
		size_t px = (size_t)(((w + 63) & ~63) * ((h + 63) & ~63));
		m->pictures = hevc_pictures(in->hevc_level, (size_t)w * h);
		/* The SPS's DPB (the current picture in it) and two more, as for the level's */
		if (in->hevc_dpb > 0 && (unsigned int)in->hevc_dpb + 2 < m->pictures)
			m->pictures = (unsigned int)in->hevc_dpb + 2;
		add(m, px / 16 * 12, m->pictures);
		side = px / 16 * 12;
		ctx = HEVC_CTX + HEVC_CTX_PX * px;
	} else if (mpegvideo(in->id)) {
		size_t stride = mb_w + 1, mv_table = (mb_h + 2) * stride + 1;
		size_t b8 = (2 * mb_w + 1) * mb_h * 2;
		/* last and next (the references), the one decoded, the engine's last
		   (mpegvideo_dec.c ff_mpv_frame_start releases the current before allocating) */
		m->pictures = 4;
		add(m, mv_table, m->pictures);
		add(m, mv_table * 4, m->pictures);
		add(m, 2 * (b8 + 4) * 2, m->pictures * 2);
		add(m, 4 * stride * mb_h, m->pictures * 2);
		side = mv_table * 5 + 2 * (2 * (b8 + 4) * 2) + 2 * 4 * stride * mb_h;
		if (in->id == AV_CODEC_ID_MPEG4) {
			add(m, stride * mb_h + 2, m->pictures);
			side += stride * mb_h + 2;
		}
		/* ff_mpv_framesize_alloc's edge emulation (280 lines) and scratchpad (128) at the
		   picture's linesize; ac_val, 16 coefficients for each block of the frame; the rest
		   of ff_mpv_init_context_frame's tables and the context itself */
		size_t edge = align_up(pl_linesize + 64, 32);
		size_t yc = (2 * mb_w + 1) * (2 * mb_h + 1) + 2 * stride * (mb_h + 1);
		ctx = MPV_CTX + edge * (280 + 128) + yc * 32 + MPV_CTX_MB * stride * (mb_h + 2);
	} else if (in->id == AV_CODEC_ID_MSVIDEO1) {
		/* Packed RGB555. The decoder reuses its previous frame, also held by the engine. */
		m->pictures = 2;
		pl[0] = 2 * align_up((size_t)w, 16) * align_up((size_t)h, 32) + POOL_EXTRA;
		pl[1] = 0;
		ctx = 32 * 1024;
	} else if (in->id == AV_CODEC_ID_MJPEG) {
		/* mjpegdec.c releases its picture before allocating the next: that one and the
		   engine's last. Two buffers as large as the largest frame (the packet's copy and the
		   unescaped scan); MJPEG's frames are all key frames, near their mean size. */
		m->pictures = 2;
		size_t frame = (size_t)in->w * in->h * 3 / 8; /* 3 bits a pixel */
		if (in->video_bps && in->fps_x100) {
			size_t mean = (size_t)((uint64_t)in->video_bps * 100 / 8 / in->fps_x100);
			if (2 * mean + 16384 < frame)
				frame = 2 * mean + 16384;
		}
		ctx = MJPEG_CTX + 2 * frame;
	} else if (in->id == AV_CODEC_ID_THEORA) {
		/* current, last, golden and the engine's last */
		m->pictures = 4;
		ctx = THEORA_CTX + THEORA_CTX_PX * (size_t)w * h;
	} else if (in->id == AV_CODEC_ID_VP8) {
		/* vp8.c: five frames (current, previous, golden, altref and a free one), each with
		   its segmentation map, and the engine's last */
		m->pictures = 6;
		add(m, mb_w * mb_h, m->pictures);
		side = mb_w * mb_h;
		ctx = 128 * 1024 + 256 * mb_w * mb_h;
	} else {
		/* VP6 (vp56.c: current, previous, golden, golden 2; twice with alpha) and the
		   engine's last */
		m->pictures = in->id == AV_CODEC_ID_VP6A ? 10 : 6;
		ctx = 128 * 1024 + 256 * mb_w * mb_h;
	}
	add(m, pl[0], m->pictures);
	add(m, pl[1], m->pictures * 2);
	m->picture = pl[0] + 2 * pl[1] + side + PIC_SMALL;
	m->decoder = m->pictures * m->picture + ctx;

	/* Read-ahead: enough to bridge the container's interleaving at the stream's rates. */
	m->vq_max = in->video_bps ? clamp((uint64_t)in->video_bps / 8 * VQ_SECONDS, VQ_FLOOR, VQ_CAP)
	                          : VQ_CAP;
	m->aq_max = !in->sound      ? AQ_FLOOR
	            : in->audio_bps ? clamp((uint64_t)in->audio_bps / 8 * AQ_SECONDS, AQ_FLOOR, AQ_CAP)
	                            : AQ_CAP;
	size_t views = (size_t)in->screen_w * in->screen_h * 2 * (in->vuy ? 4 : 2);
	m->buffers = m->vq_max + m->aq_max + feed_cap + views + VMEM_REST;
	m->total = m->decoder + m->buffers;
}

/* In use when a file opens, the player and FFmpeg included, with every other app closed: 2.83 MB on
   the S66 (6.8 MB of heap), 3.52 MB on the S75 and 3.84 MB on the EL71 (15.3 MB). A little less
   here, so that a clip with a chance isn't called too large. */
#define USED_SMALL (2700u * 1000)
#define USED_LARGE (3400u * 1000)
#define LARGE_HEAP (8u << 20)

bool vmem_ever_fits(size_t need, size_t heap) {
	size_t used = heap > LARGE_HEAP ? USED_LARGE : USED_SMALL;
	return heap > used && need <= heap - used;
}
