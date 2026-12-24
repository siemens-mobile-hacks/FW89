/* SPDX-License-Identifier: MIT */
/* MPEG audio and ADTS frame headers. Alone in this file: the video package links it without the
   rest of the library (sdk/CMakeLists.txt). */
#include "internal.h"

/* clang-format off */
static const uint16_t br_table[5][16] = {
	{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0}, /* V1 L1 */
	{0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},	   /* V1 L2 */
	{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},	   /* V1 L3 */
	{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},	   /* V2 L1 */
	{0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},	   /* V2 L2/L3 */
};
/* clang-format on */

/* clang-format off */
static const uint32_t rate_table[3][3] = {
	{44100, 48000, 32000},
	{22050, 24000, 16000},
	{11025, 12000, 8000},
};
/* clang-format on */

bool tags_mpeg_frame(const uint8_t b[4], struct tags_mpeg_frame *h) {
	unsigned v, l, bi, si, pad;

	if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0)
		return false;
	v = (b[1] >> 3) & 3;
	l = (b[1] >> 1) & 3;
	bi = b[2] >> 4;
	si = (b[2] >> 2) & 3;
	pad = (b[2] >> 1) & 1;
	if (v == 1 || l == 0 || bi == 0 || bi == 15 || si == 3)
		return false;
	h->version = v == 3 ? 1 : v == 2 ? 2 : 25;
	h->layer = (uint8_t)(4 - l);
	h->channels = (b[3] >> 6) == 3 ? 1 : 2;
	h->padding = (uint8_t)pad;
	h->bitrate = br_table[h->version == 1 ? h->layer - 1 : (h->layer == 1 ? 3 : 4)][bi];
	h->sample_rate = rate_table[h->version == 1 ? 0 : h->version == 2 ? 1 : 2][si];
	if (h->layer == 1) {
		h->frame_len = (12 * h->bitrate * 1000 / h->sample_rate + pad) * 4;
		h->samples = 384;
	} else if (h->layer == 2 || h->version == 1) {
		h->frame_len = 144 * h->bitrate * 1000 / h->sample_rate + pad;
		h->samples = 1152;
	} else {
		h->frame_len = 72 * h->bitrate * 1000 / h->sample_rate + pad;
		h->samples = 576;
	}
	return h->frame_len >= 4;
}

const uint32_t tags_adts_rates[16] = {
        96000,
        88200,
        64000,
        48000,
        44100,
        32000,
        24000,
        22050,
        16000,
        12000,
        11025,
        8000,
        7350,
};

bool tags_adts_frame(const uint8_t b[7], struct tags_adts_frame *f) {
	if (b[0] != 0xFF || (b[1] & 0xF6) != 0xF0)
		return false;
	f->object_type = (uint8_t)((b[2] >> 6) + 1);
	f->rate_index = (b[2] >> 2) & 0xF;
	f->sample_rate = tags_adts_rates[f->rate_index];
	f->channels = (uint8_t)(((b[2] & 1) << 2) | (b[3] >> 6));
	f->frame_len = ((uint32_t)(b[3] & 3) << 11) | ((uint32_t)b[4] << 3) | (b[5] >> 5);
	f->header_len = (b[1] & 1) ? 7 : 9;
	f->raw_blocks = (uint8_t)((b[6] & 3) + 1);
	return f->sample_rate && f->frame_len >= 7;
}
