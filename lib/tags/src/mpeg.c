/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

static bool adts_header(const uint8_t *b, uint32_t *rate, uint32_t *len, uint8_t *ch) {
	struct tags_adts_frame f;

	if (!tags_adts_frame(b, &f))
		return false;
	*rate = f.sample_rate;
	*len = f.frame_len;
	*ch = f.channels;
	return true;
}

static void adts_parse(struct ctx *c, uint64_t pos) {
	uint8_t b[7];
	uint32_t rate = 0, len, frames = 0;
	uint64_t total = 0, p = pos;
	uint8_t ch = 0;

	while (frames < 256 && rd_get(&c->rd, p, b, 7)) {
		uint32_t r;
		if (!adts_header(b, &r, &len, &ch) || (rate && r != rate))
			break;
		rate = r;
		total += len;
		frames++;
		p += len;
	}
	c->t->format = TAGS_FMT_AAC;
	c->t->sample_rate = rate;
	c->t->channels = ch;
	if (frames && rate) {
		uint64_t est = (c->audio_end - pos) * frames / total;
		c->t->bitrate = (uint32_t)(total * 8 * rate / (1024ull * frames));
		if (est * 1024 / rate < UINT32_MAX / 1000)
			c->t->duration_ms = (uint32_t)(est * 1024 * 1000 / rate);
	}
}

struct bits {
	const uint8_t *b;
	size_t n, pos; /* in bits */
	bool over;
};

static uint32_t getbits(struct bits *s, unsigned k) {
	uint32_t v = 0;

	for (unsigned i = 0; i < k; i++, s->pos++) {
		if (s->pos >= s->n) {
			s->over = true;
			return 0;
		}
		v = v << 1 | ((s->b[s->pos >> 3] >> (7 - (s->pos & 7))) & 1u);
	}
	return v;
}

bool tags_adif_header(const uint8_t *b, size_t n, struct tags_adif_header *h) {
	struct bits s = {b, (n < TAGS_ADIF_MAX ? n : TAGS_ADIF_MAX) * 8u, 32, false};

	memset(h, 0, sizeof(*h));
	if (n < 4 || memcmp(b, "ADIF", 4) != 0)
		return false;
	if (getbits(&s, 1))
		s.pos += 72; /* copyright_id */
	s.pos += 2;      /* original_copy, home */
	h->variable_rate = getbits(&s, 1);
	h->bitrate = getbits(&s, 23);
	unsigned pces = getbits(&s, 4) + 1;
	for (unsigned p = 0; p < pces && !s.over; p++) {
		if (!h->variable_rate)
			s.pos += 20; /* adif_buffer_fullness */
		s.pos += 4;      /* element_instance_tag */
		unsigned profile = getbits(&s, 2), rate_index = getbits(&s, 4);
		unsigned front = getbits(&s, 4), side = getbits(&s, 4), back = getbits(&s, 4);
		unsigned lfe = getbits(&s, 2), assoc = getbits(&s, 3), cc = getbits(&s, 4);
		for (unsigned i = 0; i < 3; i++) {
			if (getbits(&s, 1))
				s.pos += i == 2 ? 3 : 4; /* mixdown element numbers, matrix index */
		}
		unsigned channels = lfe;
		for (unsigned i = 0; i < front + side + back; i++) {
			unsigned cpe = getbits(&s, 1), tag = getbits(&s, 4);
			channels += cpe ? 2 : 1;
			if (p == 0 && i == 0) {
				h->first_id = (uint8_t)cpe;
				h->first_tag = (uint8_t)tag;
			}
		}
		s.pos += 4u * (lfe + assoc) + 5u * cc;
		s.pos = (s.pos + 7) & ~(size_t)7;
		s.pos += 8u * getbits(&s, 8); /* the comment */
		if (p == 0) {
			h->object_type = (uint8_t)(profile + 1);
			h->rate_index = (uint8_t)rate_index;
			h->sample_rate = tags_adts_rates[rate_index];
			h->channels = (uint8_t)channels;
			h->elements = (uint8_t)(front + side + back + lfe);
		}
	}
	s.pos = (s.pos + 7) & ~(size_t)7;
	if (s.over || s.pos > s.n || !h->sample_rate || !h->channels)
		return false;
	h->header_len = (uint32_t)(s.pos / 8);
	return true;
}

void adif_parse(struct ctx *c, uint64_t off) {
	uint8_t b[TAGS_ADIF_MAX];
	struct tags_adif_header h;
	uint64_t end = c->audio_end;
	size_t n = end - off < sizeof(b) ? (size_t)(end - off) : sizeof(b);

	n = rd_read(&c->rd, off, b, n);
	if (!tags_adif_header(b, n, &h))
		return;
	c->t->format = TAGS_FMT_AAC;
	c->t->sample_rate = h.sample_rate;
	c->t->channels = h.channels;
	c->t->bitrate = h.bitrate;
	/* No frames to count: the length follows from the stated rate (the peak when variable). */
	if (h.bitrate && end > off + h.header_len) {
		uint64_t ms = (end - off - h.header_len) * 8000 / h.bitrate;
		c->t->duration_ms = ms <= UINT32_MAX ? (uint32_t)ms : UINT32_MAX;
	}
}

/* Frame count from a Xing/Info or VBRI header in the first frame, or 0. */
static uint32_t vbr_frames(struct ctx *c, uint64_t pos, const struct tags_mpeg_frame *h) {
	uint8_t b[20];
	unsigned side = h->version == 1 ? (h->channels == 1 ? 17 : 32) : (h->channels == 1 ? 9 : 17);

	if (rd_get(&c->rd, pos + 4 + side, b, 12) &&
	        (memcmp(b, "Xing", 4) == 0 || memcmp(b, "Info", 4) == 0) && (be32(b + 4) & 1))
		return be32(b + 8);
	if (rd_get(&c->rd, pos + 36, b, 18) && memcmp(b, "VBRI", 4) == 0)
		return be32(b + 14);
	return 0;
}

void mpeg_parse(struct ctx *c, uint64_t off) {
	uint8_t b[RD_WINDOW];
	uint64_t pos = off, limit = off + SYNC_SEARCH_BYTES;
	struct tags_mpeg_frame h, h2;

	if (limit > c->audio_end)
		limit = c->audio_end;
	while (pos + 4 <= limit) {
		size_t n = rd_read(
		        &c->rd, pos, b, limit - pos < sizeof(b) ? (size_t)(limit - pos) : sizeof(b));
		if (n < 4)
			return;
		for (size_t i = 0; i + 4 <= n; i++) {
			uint32_t r, len;
			uint8_t ch;
			uint8_t nb[7];
			uint64_t at = pos + i;
			if (b[i] != 0xFF)
				continue;
			if (i + 7 <= n && adts_header(b + i, &r, &len, &ch)) {
				if (at + len >= c->audio_end ||
				        (rd_get(&c->rd, at + len, nb, 7) && adts_header(nb, &r, &len, &ch))) {
					adts_parse(c, at);
					return;
				}
				continue;
			}
			if (!tags_mpeg_frame(b + i, &h))
				continue;
			/* The next frame must agree, unless the file ends. */
			if (at + h.frame_len + 4 <= c->audio_end) {
				if (!rd_get(&c->rd, at + h.frame_len, nb, 4) || !tags_mpeg_frame(nb, &h2) ||
				        h2.version != h.version || h2.layer != h.layer ||
				        h2.sample_rate != h.sample_rate)
					continue;
			}
			c->t->format = TAGS_FMT_MP3;
			c->t->sample_rate = h.sample_rate;
			c->t->channels = h.channels;
			uint32_t frames = vbr_frames(c, at, &h);
			uint64_t bytes = c->audio_end - at;
			if (frames) {
				uint64_t ms = (uint64_t)frames * h.samples * 1000 / h.sample_rate;
				if (ms && ms <= UINT32_MAX) {
					c->t->duration_ms = (uint32_t)ms;
					c->t->bitrate = (uint32_t)(bytes * 8000 / ms);
				}
			} else {
				uint64_t ms = bytes * 8 / h.bitrate;
				c->t->bitrate = h.bitrate * 1000;
				if (ms <= UINT32_MAX)
					c->t->duration_ms = (uint32_t)ms;
			}
			return;
		}
		pos += n - 3;
	}
}

void amr_parse(struct ctx *c, uint64_t off) {
	static const uint8_t nb_size[16] = {13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1};
	static const uint8_t wb_size[16] = {18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 1, 1, 1, 1, 1, 1};
	uint8_t h[10];
	bool wb;
	unsigned hl;

	if (!rd_get(&c->rd, off, h, 10))
		return;
	wb = memcmp(h, "#!AMR-WB\n", 9) == 0;
	if (!wb && memcmp(h, "#!AMR\n", 6) != 0)
		return;
	hl = wb ? 9 : 6;
	c->t->format = wb ? TAGS_FMT_AMR_WB : TAGS_FMT_AMR;
	c->t->sample_rate = wb ? 16000 : 8000;
	c->t->channels = 1;
	uint8_t ft = (h[hl] >> 3) & 0xF;
	uint8_t fs = wb ? wb_size[ft] : nb_size[ft];
	if (fs > 1 && c->audio_end > off + hl) {
		uint64_t frames = (c->audio_end - off - hl) / fs;
		if (frames < UINT32_MAX / 20)
			c->t->duration_ms = (uint32_t)(frames * 20);
		c->t->bitrate = fs * 8 * 50;
	}
}
