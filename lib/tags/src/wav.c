/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

static void info_list(struct ctx *c, uint64_t pos, uint64_t end) {
	unsigned n;

	c->t->tag_types |= TAGS_HAS_RIFF_INFO;
	for (n = 0; n < MAX_RIFF_CHUNKS && end - pos >= 8; n++) {
		uint8_t h[8], v[TEXT_READ_MAX];
		if (!rd_get(&c->rd, pos, h, 8))
			return;
		uint64_t len = le32(h + 4), body = pos + 8;
		if (len > end - body) {
			c->t->damaged = true;
			len = end - body;
		}
		size_t k = len < sizeof(v) - 1 ? (size_t)len : sizeof(v) - 1;
		k = rd_read(&c->rd, body, v, k);
		v[k] = 0;
		enum tx_enc enc = legacy_enc(c, v, k);
		if (memcmp(h, "INAM", 4) == 0) {
			set_text(c, F_TITLE, enc, v, k);
		} else if (memcmp(h, "IART", 4) == 0) {
			set_text(c, F_ARTIST, enc, v, k);
		} else if (memcmp(h, "IPRD", 4) == 0) {
			set_text(c, F_ALBUM, enc, v, k);
		} else if (memcmp(h, "IGNR", 4) == 0) {
			char g[TAGS_GENRE_MAX] = "";
			tx_append_utf8(enc, v, k, g, sizeof(g));
			set_genre_text(c, g);
		} else if (memcmp(h, "ICRD", 4) == 0) {
			set_year(c, (const char *)v);
		} else if (memcmp(h, "ITRK", 4) == 0 || memcmp(h, "IPRT", 4) == 0) {
			set_number_pair((const char *)v, &c->t->track, &c->t->track_total);
		}
		pos = body + len + (len & 1);
	}
}

void wav_parse(struct ctx *c, uint64_t off) {
	uint8_t h[12];
	uint64_t pos = off + 12, end, data_len = 0, data_pos = 0;
	uint64_t info_pos = 0, info_end = 0, id3_pos = 0, id3_end = 0;
	uint32_t byte_rate = 0;
	unsigned n;

	if (!rd_get(&c->rd, off, h, 12))
		return;
	c->t->format = TAGS_FMT_WAV;
	end = off + 8 + (uint64_t)le32(h + 4);
	if (end > c->rd.size)
		end = c->rd.size;

	for (n = 0; n < MAX_RIFF_CHUNKS && end - pos >= 8 && pos < end; n++) {
		uint8_t ch[8];
		if (!rd_get(&c->rd, pos, ch, 8))
			break;
		uint64_t len = le32(ch + 4), body = pos + 8;
		if (len > end - body) {
			if (memcmp(ch, "data", 4) != 0)
				c->t->damaged = true;
			len = end - body;
		}
		if (memcmp(ch, "fmt ", 4) == 0 && len >= 16) {
			uint8_t f[16];
			if (rd_get(&c->rd, body, f, 16)) {
				c->t->channels = (uint8_t)le16(f + 2);
				c->t->sample_rate = le32(f + 4);
				byte_rate = le32(f + 8);
			}
		} else if (memcmp(ch, "data", 4) == 0) {
			data_pos = body;
			data_len = len;
		} else if (memcmp(ch, "LIST", 4) == 0 && len >= 4) {
			uint8_t t[4];
			if (rd_get(&c->rd, body, t, 4) && memcmp(t, "INFO", 4) == 0 && !info_pos) {
				info_pos = body + 4;
				info_end = body + len;
			}
		} else if ((memcmp(ch, "id3 ", 4) == 0 || memcmp(ch, "ID3 ", 4) == 0) && !id3_pos) {
			id3_pos = body;
			id3_end = body + len;
		}
		pos = body + len + (len & 1);
	}
	(void)data_pos;
	if (byte_rate) {
		c->t->bitrate = byte_rate * 8;
		if (data_len / byte_rate < UINT32_MAX / 1000)
			c->t->duration_ms = (uint32_t)(data_len * 1000 / byte_rate);
	}
	/* The ID3 chunk carries Unicode text, so it comes before INFO. */
	if (id3_pos) {
		uint64_t size;
		id3v2_parse_at(c, id3_pos, id3_end, &size);
	}
	if (info_pos)
		info_list(c, info_pos, info_end);
}
