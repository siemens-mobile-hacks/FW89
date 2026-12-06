/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

struct mp4 {
	struct ctx *c;
	unsigned atoms;
	uint32_t timescale;
	uint64_t duration;
	uint32_t sample_rate;
	uint8_t channels;
	uint8_t codec; /* 0: none seen, 1: AAC, 2: other */
	bool clamped;  /* the last atom claimed more than its parent holds */
};

static bool is_type(const uint8_t *t, const char *s) {
	return memcmp(t, s, 4) == 0;
}

/* Reads an atom header at pos; returns false at the end or on garbage. */
static bool atom_header(struct mp4 *m, uint64_t pos, uint64_t end, uint8_t type[4], uint64_t *body,
        uint64_t *aend) {
	uint8_t h[16];
	uint64_t size;
	unsigned hdr = 8;

	m->clamped = false;
	if (end - pos < 8 || !rd_get(&m->c->rd, pos, h, 8))
		return false;
	if (++m->atoms > MAX_ATOMS) {
		m->c->t->damaged = true;
		return false;
	}
	size = be32(h);
	memcpy(type, h + 4, 4);
	if (size == 1) {
		if (end - pos < 16 || !rd_get(&m->c->rd, pos + 8, h + 8, 8))
			return false;
		size = be64(h + 8);
		hdr = 16;
	} else if (size == 0) {
		size = end - pos;
	}
	if (size < hdr) {
		m->c->t->damaged = true;
		return false;
	}
	if (size > end - pos) {
		m->c->t->damaged = true;
		m->clamped = true;
		size = end - pos;
	}
	*body = pos + hdr;
	*aend = pos + size;
	return true;
}

static void item_text(struct mp4 *m, enum field f, uint32_t dtype, uint64_t pos, uint64_t end) {
	uint8_t b[TEXT_READ_MAX];
	size_t n = end - pos < sizeof(b) ? (size_t)(end - pos) : sizeof(b);

	n = rd_read(&m->c->rd, pos, b, n);
	if (f == F_GENRE) {
		char g[TAGS_GENRE_MAX];
		g[0] = '\0';
		tx_append_utf8(dtype == 2 ? TX_UTF16BE : TX_UTF8, b, n, g, sizeof(g));
		finish_text(g);
		set_text(m->c, F_GENRE, TX_UTF8, (const uint8_t *)g, strlen(g));
		return;
	}
	set_text(m->c, f, dtype == 2 ? TX_UTF16BE : TX_UTF8, b, n);
}

static void item(struct mp4 *m, const uint8_t key[4], uint64_t pos, uint64_t end) {
	struct ctx *c = m->c;
	uint8_t type[4];
	uint64_t body, aend;

	while (atom_header(m, pos, end, type, &body, &aend)) {
		pos = aend;
		if (!is_type(type, "data") || aend - body < 8)
			continue;
		uint8_t d[8];
		if (!rd_get(&c->rd, body, d, 8))
			return;
		uint32_t dtype = be32(d) & 0xFFFFFF;
		uint64_t p = body + 8;
		uint8_t v[8];
		size_t vn = aend - p < 8 ? (size_t)(aend - p) : 8;

		if (is_type(key, "\xa9nam")) {
			item_text(m, F_TITLE, dtype, p, aend);
		} else if (is_type(key, "\xa9"
		                        "ART")) {
			item_text(m, F_ARTIST, dtype, p, aend);
		} else if (is_type(key, "aART")) {
			item_text(m, F_ALBUM_ARTIST, dtype, p, aend);
		} else if (is_type(key, "\xa9"
		                        "alb")) {
			item_text(m, F_ALBUM, dtype, p, aend);
		} else if (is_type(key, "\xa9gen")) {
			item_text(m, F_GENRE, dtype, p, aend);
		} else if (is_type(key, "gnre")) {
			if (rd_get(&c->rd, p, v, 2) && vn >= 2) {
				unsigned g = be16(v);
				const char *name = g ? id3_genre_name(g - 1) : NULL;
				if (name)
					set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)name, strlen(name));
			}
		} else if (is_type(key, "\xa9"
		                        "day")) {
			char y[8] = {0};
			if (vn >= 4 && rd_get(&c->rd, p, y, 4))
				set_year(c, y);
		} else if (is_type(key, "trkn") || is_type(key, "disk")) {
			if (vn >= 6 && rd_get(&c->rd, p, v, 6)) {
				bool trk = is_type(key, "trkn");
				uint16_t *num = trk ? &c->t->track : &c->t->disc;
				uint16_t *tot = trk ? &c->t->track_total : &c->t->disc_total;
				if (!*num)
					*num = be16(v + 2);
				if (!*tot)
					*tot = be16(v + 4);
			}
		} else if (is_type(key, "covr") && !m->clamped) {
			struct tags_picture pic;
			memset(&pic, 0, sizeof(pic));
			if (aend - p > UINT32_MAX)
				continue;
			pic.offset = p;
			pic.end = aend;
			pic.length = (uint32_t)(aend - p);
			pic.source = TAGS_PIC_MP4_COVR;
			pic.type = 3;
			pic.mime = dtype == 14 ? TAGS_MIME_PNG : TAGS_MIME_JPEG;
			offer_picture(c, &pic, 2);
		}
		if (!is_type(key, "covr"))
			return;
	}
}

static void stsd(struct mp4 *m, uint64_t body, uint64_t end) {
	uint8_t e[36];

	if (m->codec || end - body < 8 + sizeof(e) || !rd_get(&m->c->rd, body + 8, e, sizeof(e)))
		return;
	if (is_type(e + 4, "mp4a")) {
		m->codec = 1;
		m->channels = (uint8_t)be16(e + 24);
		m->sample_rate = be16(e + 32);
	} else {
		m->codec = 2;
	}
}

static void mvhd(struct mp4 *m, uint64_t body, uint64_t end) {
	uint8_t b[32];

	if (end - body < 20 || !rd_get(&m->c->rd, body, b, end - body < 32 ? 20 : 32))
		return;
	if (b[0] == 1 && end - body >= 32) {
		m->timescale = be32(b + 20);
		m->duration = be64(b + 24);
	} else {
		m->timescale = be32(b + 12);
		m->duration = be32(b + 16);
	}
}

static void walk(struct mp4 *m, uint64_t pos, uint64_t end, int depth) {
	uint8_t type[4];
	uint64_t body, aend;

	if (depth > MAX_ATOM_DEPTH) {
		m->c->t->damaged = true;
		return;
	}
	while (atom_header(m, pos, end, type, &body, &aend)) {
		pos = aend;
		if (is_type(type, "moov") || is_type(type, "udta") || is_type(type, "trak") ||
		        is_type(type, "mdia") || is_type(type, "minf") || is_type(type, "stbl")) {
			walk(m, body, aend, depth + 1);
		} else if (is_type(type, "meta")) {
			uint8_t t[4];
			/* iTunes writes meta as a full box (4 bytes of version and flags), QuickTime
			 * doesn't. */
			if (aend - body >= 8 && rd_get(&m->c->rd, body + 4, t, 4) && !is_type(t, "hdlr") &&
			        !is_type(t, "ilst"))
				body += 4;
			walk(m, body, aend, depth + 1);
		} else if (is_type(type, "ilst")) {
			uint8_t key[4];
			uint64_t ib, ie, ip = body;
			m->c->t->tag_types |= TAGS_HAS_MP4;
			while (atom_header(m, ip, aend, key, &ib, &ie)) {
				ip = ie;
				item(m, key, ib, ie);
			}
		} else if (is_type(type, "mvhd")) {
			mvhd(m, body, aend);
		} else if (is_type(type, "stsd")) {
			stsd(m, body, aend);
		}
	}
}

void mp4_parse(struct ctx *c) {
	struct mp4 m;

	memset(&m, 0, sizeof(m));
	m.c = c;
	walk(&m, 0, c->rd.size, 0);
	c->t->format = m.codec == 2 ? TAGS_FMT_MP4 : TAGS_FMT_M4A;
	c->t->channels = m.channels;
	c->t->sample_rate = m.sample_rate;
	if (m.timescale && m.duration) {
		uint64_t ms = m.duration * 1000 / m.timescale;
		if (m.duration < UINT64_MAX / 1000 && ms <= UINT32_MAX)
			c->t->duration_ms = (uint32_t)ms;
	}
}
