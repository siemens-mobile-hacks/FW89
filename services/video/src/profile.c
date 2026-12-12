/* SPDX-License-Identifier: MIT */
#include "profile.h"

#include <stdio.h>

#include <libavcodec/defs.h>

struct name {
	int id;
	const char *name;
};

static const struct name h264[] = {{AV_PROFILE_H264_BASELINE, "Baseline"},
        {AV_PROFILE_H264_CONSTRAINED_BASELINE, "Constrained Baseline"},
        {AV_PROFILE_H264_MAIN, "Main"}, {AV_PROFILE_H264_EXTENDED, "Extended"},
        {AV_PROFILE_H264_HIGH, "High"}, {AV_PROFILE_H264_HIGH_10, "High 10"},
        {AV_PROFILE_H264_HIGH_10_INTRA, "High 10 Intra"}, {AV_PROFILE_H264_HIGH_422, "High 4:2:2"},
        {AV_PROFILE_H264_HIGH_422_INTRA, "High 4:2:2 Intra"},
        {AV_PROFILE_H264_HIGH_444, "High 4:4:4"},
        {AV_PROFILE_H264_HIGH_444_PREDICTIVE, "High 4:4:4 Predictive"},
        {AV_PROFILE_H264_HIGH_444_INTRA, "High 4:4:4 Intra"},
        {AV_PROFILE_H264_CAVLC_444, "CAVLC 4:4:4"},
        {AV_PROFILE_H264_MULTIVIEW_HIGH, "Multiview High"},
        {AV_PROFILE_H264_STEREO_HIGH, "Stereo High"}, {0, NULL}};

static const struct name hevc[] = {{AV_PROFILE_HEVC_MAIN, "Main"},
        {AV_PROFILE_HEVC_MAIN_10, "Main 10"},
        {AV_PROFILE_HEVC_MAIN_STILL_PICTURE, "Main Still Picture"}, {AV_PROFILE_HEVC_REXT, "Rext"},
        {AV_PROFILE_HEVC_MULTIVIEW_MAIN, "Multiview Main"}, {AV_PROFILE_HEVC_SCC, "SCC"},
        {0, NULL}};

static const struct name mpeg4[] = {{AV_PROFILE_MPEG4_SIMPLE, "Simple"},
        {AV_PROFILE_MPEG4_SIMPLE_SCALABLE, "Simple Scalable"}, {AV_PROFILE_MPEG4_CORE, "Core"},
        {AV_PROFILE_MPEG4_MAIN, "Main"}, {AV_PROFILE_MPEG4_N_BIT, "N-bit"},
        {AV_PROFILE_MPEG4_HYBRID, "Hybrid"},
        {AV_PROFILE_MPEG4_ADVANCED_REAL_TIME, "Advanced Real Time"},
        {AV_PROFILE_MPEG4_CORE_SCALABLE, "Core Scalable"},
        {AV_PROFILE_MPEG4_ADVANCED_CODING, "Advanced Coding"},
        {AV_PROFILE_MPEG4_ADVANCED_CORE, "Advanced Core"},
        {AV_PROFILE_MPEG4_SIMPLE_STUDIO, "Simple Studio"},
        {AV_PROFILE_MPEG4_ADVANCED_SIMPLE, "Advanced Simple"}, {0, NULL}};

static const struct name mpeg2[] = {{AV_PROFILE_MPEG2_422, "4:2:2"},
        {AV_PROFILE_MPEG2_HIGH, "High"}, {AV_PROFILE_MPEG2_SS, "Spatially Scalable"},
        {AV_PROFILE_MPEG2_SNR_SCALABLE, "SNR Scalable"}, {AV_PROFILE_MPEG2_MAIN, "Main"},
        {AV_PROFILE_MPEG2_SIMPLE, "Simple"}, {0, NULL}};

static const struct name mpeg2_levels[] = {
        {4, "High"}, {6, "High 1440"}, {8, "Main"}, {10, "Low"}, {0, NULL}};

static const struct name mjpeg[] = {{AV_PROFILE_MJPEG_HUFFMAN_BASELINE_DCT, "Baseline"},
        {AV_PROFILE_MJPEG_HUFFMAN_EXTENDED_SEQUENTIAL_DCT, "Extended"},
        {AV_PROFILE_MJPEG_HUFFMAN_PROGRESSIVE_DCT, "Progressive"},
        {AV_PROFILE_MJPEG_HUFFMAN_LOSSLESS, "Lossless"}, {AV_PROFILE_MJPEG_JPEG_LS, "JPEG-LS"},
        {0, NULL}};

static const struct name aac[] = {{AV_PROFILE_AAC_LOW, "LC"}, {AV_PROFILE_AAC_HE, "HE-AAC"},
        {AV_PROFILE_AAC_HE_V2, "HE-AACv2"}, {AV_PROFILE_AAC_LD, "LD"}, {AV_PROFILE_AAC_ELD, "ELD"},
        {AV_PROFILE_AAC_MAIN, "Main"}, {AV_PROFILE_AAC_SSR, "SSR"}, {AV_PROFILE_AAC_LTP, "LTP"},
        {AV_PROFILE_AAC_USAC, "xHE-AAC"}, {AV_PROFILE_MPEG2_AAC_LOW, "LC"},
        {AV_PROFILE_MPEG2_AAC_HE, "HE-AAC"}, {0, NULL}};

static const char *find(const struct name *t, int id) {
	for (; t && t->name; t++)
		if (t->id == id)
			return t->name;
	return NULL;
}

static void put(char *out, size_t cap, const char *s) {
	snprintf(out, cap, "%s", s ? s : "");
}

void vprof_video(enum AVCodecID id, int profile, char *out, size_t cap) {
	const char *s = NULL;

	if (profile != AV_PROFILE_UNKNOWN) {
		switch (id) {
			case AV_CODEC_ID_H264:
				s = find(h264, profile);
				if (!s) /* constraint flags the table doesn't name */
					s = find(h264, profile & 0xff);
				break;
			case AV_CODEC_ID_HEVC:
				s = find(hevc, profile);
				break;
			case AV_CODEC_ID_MPEG4:
				s = find(mpeg4, profile);
				break;
			case AV_CODEC_ID_MPEG2VIDEO:
				s = find(mpeg2, profile);
				break;
			case AV_CODEC_ID_MJPEG:
				s = find(mjpeg, profile);
				break;
			default:
				break;
		}
	}
	put(out, cap, s);
}

void vprof_level(enum AVCodecID id, int profile, int level, char *out, size_t cap) {
	put(out, cap, NULL);
	if (level == AV_LEVEL_UNKNOWN || level < 0)
		return;
	switch (id) {
		case AV_CODEC_ID_H264:
			if (level == 9)
				put(out, cap, "1b");
			else if (level > 0)
				snprintf(out, cap, "%d.%d", level / 10, level % 10);
			break;
		case AV_CODEC_ID_HEVC: /* general_level_idc: 30 times the level */
			if (level > 0)
				snprintf(out, cap, "%d.%d", level / 30, level % 30 / 3);
			break;
		case AV_CODEC_ID_MPEG4: /* profile_and_level_indication's low four bits (Annex G) */
			if (profile == AV_PROFILE_MPEG4_SIMPLE && (level == 8 || level == 9))
				put(out, cap, level == 8 ? "0" : "0b");
			else if (profile == AV_PROFILE_MPEG4_ADVANCED_SIMPLE && level == 7)
				put(out, cap, "3b");
			else if (profile != AV_PROFILE_UNKNOWN)
				snprintf(out, cap, "%d", level);
			break;
		case AV_CODEC_ID_MPEG2VIDEO:
			put(out, cap, find(mpeg2_levels, level));
			break;
		default:
			break;
	}
}

void vprof_audio(enum AVCodecID id, int profile, char *out, size_t cap) {
	put(out, cap,
	        id == AV_CODEC_ID_AAC && profile != AV_PROFILE_UNKNOWN ? find(aac, profile) : NULL);
}

struct bits {
	const uint8_t *p;
	int len, at; /* in bits */
};

static unsigned get(struct bits *b, int n) {
	unsigned v = 0;

	while (n--) {
		v <<= 1;
		if (b->at < b->len)
			v |= (b->p[b->at >> 3] >> (7 - (b->at & 7))) & 1;
		b->at++;
	}
	return v;
}

static void rate_index(struct bits *b) {
	if (get(b, 4) == 15)
		get(b, 24);
}

int vprof_aac_config(const uint8_t *asc, int len) {
	struct bits b = {asc, len * 8, 0};

	if (!asc || len < 2)
		return AV_PROFILE_UNKNOWN;
	unsigned aot = get(&b, 5);
	if (aot == 31)
		aot = 32 + get(&b, 6);
	rate_index(&b);
	unsigned ch = get(&b, 4);
	if (aot == 5 || aot == 29)
		return aot == 5 ? AV_PROFILE_AAC_HE : AV_PROFILE_AAC_HE_V2;
	if (aot == 0)
		return AV_PROFILE_UNKNOWN;
	/* LC's GASpecificConfig, then the backward-compatible SBR and PS extension (a program
	   config element, channel configuration 0, isn't read). */
	if (aot == 2 && ch) {
		get(&b, 1);
		if (get(&b, 1))
			get(&b, 14);
		get(&b, 1);
		if (b.len - b.at >= 16 && get(&b, 11) == 0x2b7 && get(&b, 5) == 5 && get(&b, 1)) {
			rate_index(&b);
			if (b.len - b.at >= 12 && get(&b, 11) == 0x548 && get(&b, 1))
				return AV_PROFILE_AAC_HE_V2;
			return AV_PROFILE_AAC_HE;
		}
	}
	return (int)aot - 1;
}
