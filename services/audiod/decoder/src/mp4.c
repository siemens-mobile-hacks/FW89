/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "mp4.h"

#define MP4_MAX_ATOMS 4096
#define MP4_MAX_DEPTH 8

struct walk {
	const struct dec_reader *rd;
	uint64_t size;
	struct mp4_track *out;
	struct mp4_track cur;
	bool found;
	bool soun;
	uint32_t movie_timescale;
	unsigned atoms;
	int err;
};

static bool is(const uint8_t *t, const char *s) {
	return memcmp(t, s, 4) == 0;
}

/* Reads a box header at pos inside [pos, end). */
static bool box(struct walk *w, uint64_t pos, uint64_t end, uint8_t type[4], uint64_t *body,
        uint64_t *next) {
	uint8_t h[16];
	uint64_t size;

	if (end - pos < 8 || !dec_pread(w->rd, h, 8, pos))
		return false;
	size = dec_be32(h);
	memcpy(type, h + 4, 4);
	*body = pos + 8;
	if (size == 1) {
		if (end - pos < 16 || !dec_pread(w->rd, h + 8, 8, pos + 8))
			return false;
		size = dec_be64(h + 8);
		*body = pos + 16;
	} else if (size == 0) {
		size = end - pos;
	}
	if (size < *body - pos)
		return false;
	/* A box running past its parent is clamped: writers get the last size wrong. */
	*next = size > end - pos ? end : pos + size;
	return true;
}

static void table(struct mp4_table *tb, uint64_t off, uint32_t n, uint8_t esize) {
	memset(tb, 0, sizeof(*tb));
	tb->off = off;
	tb->n = n;
	tb->esize = esize;
}

/* Reads a full box's version and the 32-bit count after it. */
static bool full_count(struct walk *w, uint64_t body, uint64_t end, uint32_t *count, uint8_t *ver) {
	uint8_t h[8];

	if (end - body < 8 || !dec_pread(w->rd, h, 8, body))
		return false;
	*ver = h[0];
	*count = dec_be32(h + 4);
	return true;
}

static void parse_mdhd(struct walk *w, uint64_t body, uint64_t end) {
	uint8_t h[32];

	if (end - body < 24 || !dec_pread(w->rd, h, end - body < 32 ? 24 : 32, body))
		return;
	if (h[0] == 1 && end - body >= 32) {
		w->cur.timescale = dec_be32(h + 20);
		w->cur.duration = dec_be64(h + 24);
	} else {
		w->cur.timescale = dec_be32(h + 12);
		w->cur.duration = dec_be32(h + 16);
	}
}

static void parse_mvhd(struct walk *w, uint64_t body, uint64_t end) {
	uint8_t h[24];

	if (end - body < 24 || !dec_pread(w->rd, h, 24, body))
		return;
	w->movie_timescale = h[0] == 1 ? dec_be32(h + 20) : dec_be32(h + 12);
}

static void parse_elst(struct walk *w, uint64_t body, uint64_t end) {
	uint32_t n;
	uint8_t ver, e[20];
	uint64_t p = body + 8;
	unsigned esize;

	if (!full_count(w, body, end, &n, &ver))
		return;
	esize = ver == 1 ? 20 : 12;
	for (uint32_t i = 0; i < n && i < 16 && p + esize <= end; i++, p += esize) {
		if (!dec_pread(w->rd, e, esize, p))
			return;
		uint64_t dur = ver == 1 ? dec_be64(e) : dec_be32(e);
		int64_t mt = ver == 1 ? (int64_t)dec_be64(e + 8) : (int32_t)dec_be32(e + 4);
		if (mt < 0)
			continue; /* an empty edit (a delay): ignored */
		w->cur.edit_start = mt;
		w->cur.edit_duration = dur;
		return;
	}
}

/* Reads an MPEG-4 descriptor length (1-4 bytes of 7 bits). */
static bool desc_len(const uint8_t *b, uint32_t n, uint32_t *p, uint32_t *len) {
	*len = 0;
	for (int i = 0; i < 4; i++) {
		if (*p >= n)
			return false;
		uint8_t c = b[(*p)++];
		*len = *len << 7 | (c & 0x7F);
		if (!(c & 0x80))
			return true;
	}
	return true;
}

static void parse_esds(struct walk *w, uint64_t body, uint64_t end) {
	uint8_t b[128];
	uint32_t n = end - body > sizeof(b) ? (uint32_t)sizeof(b) : (uint32_t)(end - body);
	uint32_t p = 4, len;

	if (n < 8 || !dec_pread(w->rd, b, n, body))
		return;
	if (b[p++] != 0x03 || !desc_len(b, n, &p, &len) || p + 3 > n)
		return;
	uint8_t flags = b[p + 2];
	p += 3;
	if (flags & 0x80)
		p += 2;
	if (flags & 0x40) {
		if (p >= n)
			return;
		p += 1u + b[p];
	}
	if (flags & 0x20)
		p += 2;
	if (p >= n || b[p++] != 0x04 || !desc_len(b, n, &p, &len) || p + 13 > n)
		return;
	w->cur.oti = b[p];
	p += 13;
	if (p < n && b[p] == 0x05) {
		p++;
		if (!desc_len(b, n, &p, &len) || len > MP4_ASC_MAX || p + len > n)
			return;
		memcpy(w->cur.asc, b + p, len);
		w->cur.asc_len = len;
	}
}

static void walk(struct walk *w, uint64_t pos, uint64_t end, int depth);

static void parse_stsd(struct walk *w, uint64_t body, uint64_t end) {
	uint8_t e[36];
	uint64_t ebody, enext;
	uint8_t type[4];
	uint32_t n;
	uint8_t ver;

	if (!full_count(w, body, end, &n, &ver) || n == 0)
		return;
	if (!box(w, body + 8, end, type, &ebody, &enext))
		return;
	if (!is(type, "mp4a")) {
		w->cur.codec = MP4_CODEC_OTHER;
		return;
	}
	/* SampleEntry (8) + AudioSampleEntry (20); QuickTime versions 1 and 2 add 16 or 36. */
	if (enext - ebody < 28 || !dec_pread(w->rd, e, 28, ebody))
		return;
	uint16_t qt = dec_be16(e + 8);
	w->cur.channels = (uint8_t)(dec_be16(e + 16) > 255 ? 255 : dec_be16(e + 16));
	w->cur.sample_rate = dec_be32(e + 24) >> 16;
	uint64_t kids = ebody + 28 + (qt == 1 ? 16 : qt == 2 ? 36 : 0);
	w->cur.codec = MP4_CODEC_AAC;
	w->cur.oti = 0;
	if (kids < enext)
		walk(w, kids, enext, MP4_MAX_DEPTH - 2);
	/* Only AAC object types go to the AAC decoder. */
	if (!(w->cur.oti == 0x40 || (w->cur.oti >= 0x66 && w->cur.oti <= 0x68)))
		w->cur.codec = MP4_CODEC_OTHER;
}

static void walk(struct walk *w, uint64_t pos, uint64_t end, int depth) {
	uint8_t type[4], h[12];
	uint64_t body, next;

	if (depth >= MP4_MAX_DEPTH)
		return;
	while (pos < end && !w->found) {
		if (++w->atoms > MP4_MAX_ATOMS || !box(w, pos, end, type, &body, &next))
			return;
		if (is(type, "moov") || is(type, "mdia") || is(type, "minf") || is(type, "stbl") ||
		        is(type, "edts") || is(type, "wave")) {
			walk(w, body, next, depth + 1);
		} else if (is(type, "trak")) {
			memset(&w->cur, 0, sizeof(w->cur));
			w->soun = false;
			walk(w, body, next, depth + 1);
			if (w->soun && w->cur.samples && w->cur.stco.n && w->cur.stsc.n && w->cur.stts.n) {
				*w->out = w->cur;
				w->found = true;
			}
		} else if (is(type, "mvhd")) {
			parse_mvhd(w, body, next);
		} else if (is(type, "mdhd")) {
			parse_mdhd(w, body, next);
		} else if (is(type, "hdlr")) {
			if (next - body >= 12 && dec_pread(w->rd, h, 12, body))
				w->soun = is(h + 8, "soun");
		} else if (is(type, "elst")) {
			parse_elst(w, body, next);
		} else if (is(type, "stsd")) {
			parse_stsd(w, body, next);
		} else if (is(type, "esds")) {
			parse_esds(w, body, next);
		} else if (is(type, "stts") || is(type, "stsc") || is(type, "stco") || is(type, "co64")) {
			uint32_t n;
			uint8_t ver;
			if (full_count(w, body, next, &n, &ver)) {
				uint8_t es = is(type, "stts")   ? 8
				             : is(type, "stsc") ? 12
				             : is(type, "co64") ? 8
				                                : 4;
				uint64_t avail = (next - body - 8) / es;
				if (n > avail)
					n = (uint32_t)avail;
				struct mp4_table *tb = is(type, "stts")   ? &w->cur.stts
				                       : is(type, "stsc") ? &w->cur.stsc
				                                          : &w->cur.stco;
				table(tb, body + 8, n, es);
			}
		} else if (is(type, "stsz")) {
			if (next - body >= 12 && dec_pread(w->rd, h, 12, body)) {
				w->cur.fixed_size = dec_be32(h + 4);
				uint32_t n = dec_be32(h + 8);
				if (!w->cur.fixed_size) {
					uint64_t avail = (next - body - 12) / 4;
					if (n > avail)
						n = (uint32_t)avail;
				}
				w->cur.samples = n;
				table(&w->cur.stsz, body + 12, w->cur.fixed_size ? 0 : n, 4);
			}
		}
		pos = next;
	}
}

int mp4_open_track(const struct dec_reader *rd, uint64_t size, struct mp4_track *t) {
	struct walk w;

	memset(&w, 0, sizeof(w));
	w.rd = rd;
	w.size = size;
	w.out = t;
	walk(&w, 0, size, 0);
	if (!w.found)
		return DEC_ERR_FORMAT;
	t->movie_timescale = w.movie_timescale;
	if (t->codec != MP4_CODEC_AAC)
		return DEC_ERR_UNSUPPORTED;
	if (t->timescale == 0)
		return DEC_ERR_CORRUPT;
	return DEC_OK;
}

/* Entry i of a table, or NULL. */
static const uint8_t *entry(const struct dec_reader *rd, struct mp4_table *tb, uint32_t i) {
	if (i >= tb->n)
		return NULL;
	if (i < tb->first || i >= tb->first + tb->count) {
		uint32_t k = sizeof(tb->buf) / tb->esize;
		if (k > tb->n - i)
			k = tb->n - i;
		size_t n = (size_t)k * tb->esize;
		tb->count = 0;
		ssize_t got = dec_pread_some(rd, tb->buf, n, tb->off + (uint64_t)i * tb->esize);
		tb->error = got < 0;
		if (got != (ssize_t)n)
			return NULL;
		tb->first = i;
		tb->count = k;
	}
	return tb->buf + (size_t)(i - tb->first) * tb->esize;
}

bool mp4_read_failed(const struct mp4_track *t) {
	return t->stsc.error || t->stsz.error || t->stco.error;
}

static bool chunk_offset(
        const struct dec_reader *rd, struct mp4_track *t, uint32_t chunk, uint64_t *off) {
	const uint8_t *e = entry(rd, &t->stco, chunk);

	if (!e)
		return false;
	*off = t->stco.esize == 8 ? dec_be64(e) : dec_be32(e);
	return true;
}

static bool sample_size(
        const struct dec_reader *rd, struct mp4_track *t, uint32_t sample, uint32_t *size) {
	if (t->fixed_size) {
		*size = t->fixed_size;
		return sample < t->samples;
	}
	const uint8_t *e = entry(rd, &t->stsz, sample);
	if (!e)
		return false;
	*size = dec_be32(e);
	return true;
}

/* Loads stsc entry i into the cursor: samples per chunk and where the next entry starts. */
static bool stsc_load(
        const struct dec_reader *rd, struct mp4_track *t, struct mp4_cursor *c, uint32_t i) {
	const uint8_t *e = entry(rd, &t->stsc, i);

	if (!e)
		return false;
	c->stsc_i = i;
	c->per_chunk = dec_be32(e + 4);
	c->stsc_next = UINT32_MAX;
	if (i + 1 < t->stsc.n) {
		const uint8_t *n = entry(rd, &t->stsc, i + 1);
		if (!n)
			return false;
		uint32_t first = dec_be32(n);
		c->stsc_next = first ? first - 1 : 0;
	}
	return c->per_chunk != 0;
}

bool mp4_seek_sample(
        const struct dec_reader *rd, struct mp4_track *t, struct mp4_cursor *c, uint32_t sample) {
	uint64_t acc = 0;
	uint32_t i = 0;

	if (sample >= t->samples)
		return false;
	memset(c, 0, sizeof(*c));
	for (;;) {
		const uint8_t *e = entry(rd, &t->stsc, i);
		if (!e)
			return false;
		/* Loading the next entry can refill the table cache containing e. */
		uint32_t first = dec_be32(e);
		if (!stsc_load(rd, t, c, i))
			return false;
		first = first ? first - 1 : 0;
		uint32_t last = c->stsc_next == UINT32_MAX ? t->stco.n : c->stsc_next;
		if (last < first)
			return false;
		uint64_t run = (uint64_t)(last - first) * c->per_chunk;
		if (sample < acc + run) {
			c->chunk = first + (uint32_t)((sample - acc) / c->per_chunk);
			c->in_chunk = (uint32_t)((sample - acc) % c->per_chunk);
			break;
		}
		acc += run;
		if (c->stsc_next == UINT32_MAX)
			return false;
		i++;
	}
	if (!chunk_offset(rd, t, c->chunk, &c->off))
		return false;
	if (t->fixed_size)
		c->off += (uint64_t)c->in_chunk * t->fixed_size;
	for (uint32_t s = sample - c->in_chunk; !t->fixed_size && s < sample; s++) {
		uint32_t size;
		if (!sample_size(rd, t, s, &size))
			return false;
		c->off += size;
	}
	c->sample = sample;
	return true;
}

bool mp4_next(const struct dec_reader *rd, struct mp4_track *t, struct mp4_cursor *c, uint64_t *off,
        uint32_t *size) {
	if (c->sample >= t->samples || c->chunk >= t->stco.n)
		return false;
	if (!sample_size(rd, t, c->sample, size))
		return false;
	*off = c->off;
	c->sample++;
	c->off += *size;
	if (++c->in_chunk >= c->per_chunk) {
		c->in_chunk = 0;
		c->chunk++;
		if (c->chunk >= c->stsc_next && !stsc_load(rd, t, c, c->stsc_i + 1))
			return c->sample >= t->samples;
		if (c->chunk < t->stco.n && !chunk_offset(rd, t, c->chunk, &c->off))
			return false;
	}
	return true;
}

bool mp4_sample_at(const struct dec_reader *rd, struct mp4_track *t, uint64_t when,
        uint32_t *sample, uint64_t *start) {
	uint64_t time = 0, acc = 0;

	for (uint32_t i = 0; i < t->stts.n; i++) {
		const uint8_t *e = entry(rd, &t->stts, i);
		if (!e)
			return false;
		uint32_t count = dec_be32(e), delta = dec_be32(e + 4);
		if (delta && when < time + (uint64_t)count * delta) {
			uint64_t k = (when - time) / delta;
			*sample = (uint32_t)(acc + k);
			*start = time + k * delta;
			return *sample < t->samples;
		}
		time += (uint64_t)count * delta;
		acc += count;
	}
	return false;
}
