/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

/* Moves an Ogg reader to the first run of the page at r->end. A packet that continues from
 * the previous page needs the page's continuation flag. */
static bool ogg_page(struct vc_reader *r, bool continued) {
	uint8_t hdr[27], lace[255];
	unsigned nseg, i;
	uint32_t run = 0;
	struct rd *rd = &r->c->rd;

	if (++r->pages > MAX_OGG_PAGES)
		return false;
	if (!rd_get(rd, r->end, hdr, 27) || memcmp(hdr, "OggS", 4) != 0 ||
	        le32(hdr + 14) != r->serial || ((hdr[5] & 1) != 0) != continued) {
		r->c->t->damaged = true;
		return false;
	}
	nseg = hdr[26];
	if (!rd_get(rd, r->end + 27, lace, nseg))
		return false;
	r->more = true;
	for (i = 0; i < nseg; i++) {
		run += lace[i];
		if (lace[i] < 255) {
			r->more = false;
			break;
		}
	}
	r->pos = r->end + 27 + nseg;
	r->end = r->pos + run;
	return true;
}

static bool ogg_continue(struct vc_reader *r) {
	return r->more && ogg_page(r, true);
}

size_t vc_read(struct vc_reader *r, void *dst, size_t n) {
	uint8_t *d = dst;
	size_t done = 0;

	while (done < n) {
		if (r->pos >= r->end) {
			if (!r->ogg || !ogg_continue(r))
				break;
			continue;
		}
		size_t k = r->end - r->pos < n - done ? (size_t)(r->end - r->pos) : n - done;
		size_t got = rd_read(&r->c->rd, r->pos, d + done, k);
		r->pos += got;
		done += got;
		if (got < k)
			break;
	}
	return done;
}

bool vc_skip(struct vc_reader *r, uint64_t n) {
	while (n > 0) {
		if (r->pos >= r->end) {
			if (!r->ogg || !ogg_continue(r))
				return false;
			continue;
		}
		uint64_t k = r->end - r->pos < n ? r->end - r->pos : n;
		r->pos += k;
		n -= k;
	}
	return true;
}

static bool vc_u32(struct vc_reader *r, uint32_t *v) {
	uint8_t b[4];

	if (vc_read(r, b, 4) != 4)
		return false;
	*v = le32(b);
	return true;
}

/* Base64 decoding over a reader, for the picture header inside METADATA_BLOCK_PICTURE. */
struct b64r {
	struct vc_reader *r;
	uint32_t left; /* stored characters */
	uint8_t out[3], n, pos;
};

static int b64v(int ch) {
	if (ch >= 'A' && ch <= 'Z')
		return ch - 'A';
	if (ch >= 'a' && ch <= 'z')
		return ch - 'a' + 26;
	if (ch >= '0' && ch <= '9')
		return ch - '0' + 52;
	if (ch == '+')
		return 62;
	if (ch == '/')
		return 63;
	return -1;
}

static int b64_byte(struct b64r *b) {
	if (b->pos >= b->n) {
		int v[4], k = 0;
		while (k < 4 && b->left > 0) {
			uint8_t ch;
			if (vc_read(b->r, &ch, 1) != 1)
				return -1;
			b->left--;
			if (ch == '=')
				break;
			int x = b64v(ch);
			if (x >= 0)
				v[k++] = x;
		}
		if (k < 2)
			return -1;
		b->out[0] = (uint8_t)(v[0] << 2 | v[1] >> 4);
		b->out[1] = (uint8_t)(v[1] << 4 | (k > 2 ? v[2] >> 2 : 0));
		b->out[2] = (uint8_t)((k > 2 ? v[2] << 6 : 0) | (k > 3 ? v[3] : 0));
		b->n = (uint8_t)(k - 1);
		b->pos = 0;
	}
	return b->out[b->pos++];
}

/* A source of decoded bytes for the FLAC picture header: plain or base64. */
struct picsrc {
	struct vc_reader *r;
	struct b64r *b64;
	uint32_t used;
};

static bool ps_read(struct picsrc *s, uint8_t *d, size_t n) {
	for (size_t i = 0; i < n; i++) {
		int b;
		if (s->b64) {
			b = b64_byte(s->b64);
		} else {
			uint8_t x;
			b = vc_read(s->r, &x, 1) == 1 ? x : -1;
		}
		if (b < 0)
			return false;
		if (d)
			d[i] = (uint8_t)b;
		s->used++;
	}
	return true;
}

/* Parses a FLAC picture structure; on success *hdr_len is its size up to the image data. */
static bool flac_picture(
        struct picsrc *s, uint8_t *type, uint8_t *mime, uint32_t *hdr_len, uint32_t *data_len) {
	uint8_t b[32];
	char m[TAGS_MIME_MAX + 1];
	uint32_t mlen, dlen;

	if (!ps_read(s, b, 8))
		return false;
	*type = be32(b) > 255 ? 255 : b[3];
	mlen = be32(b + 4);
	if (mlen > 256)
		return false;
	size_t keep = mlen < TAGS_MIME_MAX ? mlen : TAGS_MIME_MAX;
	if (!ps_read(s, (uint8_t *)m, keep) || !ps_read(s, NULL, mlen - keep))
		return false;
	m[keep] = '\0';
	if (!ps_read(s, b, 4))
		return false;
	dlen = be32(b);
	if (dlen > 64 * 1024)
		return false;
	if (!ps_read(s, NULL, dlen) || !ps_read(s, b, 20))
		return false;
	*data_len = be32(b + 16);
	*mime = (uint8_t)mime_from_string(m);
	*hdr_len = s->used;
	return true;
}

static bool name_is(const char *name, const char *want) {
	for (; *name && *want; name++, want++) {
		char a = *name;
		if (a >= 'a' && a <= 'z')
			a = (char)(a - 32);
		if (a != *want)
			return false;
	}
	return *name == '\0' && *want == '\0';
}

static void vc_picture(struct vc_reader *r, uint32_t len) {
	struct tags_picture pic;
	struct b64r b = {r, len, {0}, 0, 0};
	struct picsrc s = {r, &b, 0};
	uint32_t hdr, dlen;
	uint8_t type, mime;

	memset(&pic, 0, sizeof(pic));
	pic.offset = r->pos;
	pic.end = r->end;
	pic.ogg = r->ogg;
	pic.ogg_more = r->more;
	pic.ogg_serial = r->serial;
	pic.coding = TAGS_PIC_BASE64;
	pic.source = TAGS_PIC_VORBIS;
	if (flac_picture(&s, &type, &mime, &hdr, &dlen) &&
	        (uint64_t)hdr + dlen <= (uint64_t)len / 4 * 3) {
		pic.skip = hdr;
		pic.length = dlen;
		pic.type = type;
		pic.mime = mime;
		offer_picture(r->c, &pic, 2);
	}
	vc_skip(r, b.left);
}

void vorbis_comments_parse(struct vc_reader *r) {
	struct ctx *c = r->c;
	uint32_t vlen, count, i;
	unsigned seen = 0; /* fields set by this tag, for multiple values */

	if (!vc_u32(r, &vlen) || !vc_skip(r, vlen) || !vc_u32(r, &count)) {
		c->t->damaged = true;
		return;
	}
	c->t->tag_types |= TAGS_HAS_VORBIS;
	if (count > MAX_COMMENTS) {
		c->t->damaged = true;
		count = MAX_COMMENTS;
	}
	for (i = 0; i < count; i++) {
		uint32_t len, nlen = 0;
		char name[32];
		uint8_t ch;

		if (!vc_u32(r, &len)) {
			c->t->damaged = true;
			return;
		}
		while (nlen < len) {
			if (vc_read(r, &ch, 1) != 1) {
				c->t->damaged = true;
				return;
			}
			nlen++;
			if (ch == '=')
				break;
			if (nlen < sizeof(name))
				name[nlen - 1] = (char)ch;
		}
		name[nlen && nlen <= sizeof(name) ? nlen - 1 : sizeof(name) - 1] = '\0';
		uint32_t vl = len - nlen;

		if (name_is(name, "METADATA_BLOCK_PICTURE")) {
			vc_picture(r, vl);
			continue;
		}
		int f = -1;
		if (name_is(name, "TITLE"))
			f = F_TITLE;
		else if (name_is(name, "ARTIST"))
			f = F_ARTIST;
		else if (name_is(name, "ALBUMARTIST") || name_is(name, "ALBUM ARTIST") ||
		         name_is(name, "ALBUM_ARTIST"))
			f = F_ALBUM_ARTIST;
		else if (name_is(name, "ALBUM"))
			f = F_ALBUM;
		else if (name_is(name, "GENRE"))
			f = F_GENRE;

		uint8_t v[TEXT_READ_MAX];
		size_t n = vl < sizeof(v) - 1 ? vl : sizeof(v) - 1;
		bool other = f < 0;
		if (other && !name_is(name, "DATE") && !name_is(name, "YEAR") &&
		        !name_is(name, "TRACKNUMBER") && !name_is(name, "TRACKTOTAL") &&
		        !name_is(name, "TOTALTRACKS") && !name_is(name, "DISCNUMBER") &&
		        !name_is(name, "DISCTOTAL") && !name_is(name, "TOTALDISCS")) {
			if (!vc_skip(r, vl)) {
				c->t->damaged = true;
				return;
			}
			continue;
		}
		if (vc_read(r, v, n) != n || !vc_skip(r, vl - n)) {
			c->t->damaged = true;
			return;
		}
		v[n] = 0;
		if (f >= 0) {
			bool again = (seen >> f) & 1;
			if (f == F_GENRE && again)
				continue;
			if (!again) {
				size_t cap;
				if (field_buf(c->t, (enum field)f, &cap)[0] != '\0')
					continue; /* set by a tag with more priority */
			}
			append_text(c, (enum field)f, TX_UTF8, v, n, false);
			seen |= 1u << f;
		} else if (name_is(name, "DATE") || name_is(name, "YEAR")) {
			set_year(c, (const char *)v);
		} else if (name_is(name, "TRACKNUMBER")) {
			set_number_pair((const char *)v, &c->t->track, &c->t->track_total);
		} else if (name_is(name, "TRACKTOTAL") || name_is(name, "TOTALTRACKS")) {
			set_number_pair((const char *)v, &c->t->track_total, NULL);
		} else if (name_is(name, "DISCNUMBER")) {
			set_number_pair((const char *)v, &c->t->disc, &c->t->disc_total);
		} else {
			set_number_pair((const char *)v, &c->t->disc_total, NULL);
		}
	}
}

void flac_parse(struct ctx *c, uint64_t off) {
	uint64_t pos = off + 4;
	unsigned blocks;
	uint64_t total_samples = 0;
	bool last = false;

	c->t->format = TAGS_FMT_FLAC;
	for (blocks = 0; blocks < MAX_FLAC_BLOCKS && !last; blocks++) {
		uint8_t h[4];
		if (!rd_get(&c->rd, pos, h, 4)) {
			c->t->damaged = true;
			break;
		}
		last = (h[0] & 0x80) != 0;
		unsigned type = h[0] & 0x7F;
		uint64_t body = pos + 4, len = be24(h + 1);
		if (len > c->rd.size - body) {
			c->t->damaged = true;
			len = c->rd.size - body;
			last = true;
		}
		if (type == 0 && len >= 18) {
			uint8_t s[18];
			if (rd_get(&c->rd, body, s, 18)) {
				c->t->sample_rate = be24(s + 10) >> 4;
				c->t->channels = (uint8_t)(((s[12] >> 1) & 7) + 1);
				total_samples = ((uint64_t)(s[13] & 0x0F) << 32) | be32(s + 14);
			}
		} else if (type == 4) {
			struct vc_reader r;
			memset(&r, 0, sizeof(r));
			r.c = c;
			r.pos = body;
			r.end = body + len;
			vorbis_comments_parse(&r);
		} else if (type == 6) {
			struct vc_reader r;
			memset(&r, 0, sizeof(r));
			r.c = c;
			r.pos = body;
			r.end = body + len;
			struct picsrc s = {&r, NULL, 0};
			struct tags_picture pic;
			uint8_t ptype, mime;
			uint32_t hdr, dlen;
			c->t->tag_types |= TAGS_HAS_FLAC_PICTURE;
			if (flac_picture(&s, &ptype, &mime, &hdr, &dlen) && hdr + (uint64_t)dlen <= len) {
				memset(&pic, 0, sizeof(pic));
				pic.offset = body + hdr;
				pic.end = body + hdr + dlen;
				pic.length = dlen;
				pic.type = ptype;
				pic.mime = mime;
				pic.source = TAGS_PIC_FLAC;
				offer_picture(c, &pic, 2);
			} else {
				c->t->damaged = true;
			}
		}
		pos = body + len;
	}
	if (c->t->sample_rate && total_samples &&
	        total_samples / c->t->sample_rate < UINT32_MAX / 1000) {
		c->t->duration_ms = (uint32_t)(total_samples * 1000 / c->t->sample_rate);
		if (c->t->duration_ms && c->audio_end > pos)
			c->t->bitrate = (uint32_t)((c->audio_end - pos) * 8000 / c->t->duration_ms);
	}
}

/* The granule position of the last page of the stream, searching back from the end. */
static uint64_t ogg_last_granule(struct ctx *c, uint32_t serial) {
	uint8_t b[RD_WINDOW + 27];
	uint64_t end = c->audio_end, searched = 0;

	while (end > 0 && searched < SYNC_SEARCH_BYTES) {
		uint64_t start = end > RD_WINDOW ? end - RD_WINDOW : 0;
		size_t n = (size_t)(end - start);
		size_t extra = c->rd.size - end < 27 ? (size_t)(c->rd.size - end) : 27;
		size_t got = rd_read(&c->rd, start, b, n + extra);
		if (got < n)
			return 0;
		for (size_t i = n; i-- > 0;) {
			if (i + 27 <= got && memcmp(b + i, "OggS", 4) == 0 && le32(b + i + 14) == serial) {
				uint64_t g = le64(b + i + 6);
				if (g != UINT64_MAX)
					return g;
			}
		}
		searched += n;
		end = start;
	}
	return 0;
}

void ogg_parse(struct ctx *c, uint64_t off) {
	uint8_t hdr[27], lace[255], id[30];
	unsigned nseg, i;
	uint32_t run = 0, serial;
	uint64_t body;

	if (!rd_get(&c->rd, off, hdr, 27) || !(hdr[5] & 2))
		return;
	serial = le32(hdr + 14);
	nseg = hdr[26];
	if (!rd_get(&c->rd, off + 27, lace, nseg))
		return;
	body = off + 27 + nseg;
	for (i = 0; i < nseg; i++)
		run += lace[i];
	if (run < 30 || !rd_get(&c->rd, body, id, 30) || memcmp(id, "\x01vorbis", 7) != 0)
		return; /* Opus, FLAC-in-Ogg, ...: not v1 formats */
	c->t->format = TAGS_FMT_VORBIS;
	c->t->channels = id[11];
	c->t->sample_rate = le32(id + 12);
	if ((int32_t)le32(id + 20) > 0)
		c->t->bitrate = le32(id + 20);

	/* The comment header starts the second page. */
	struct vc_reader r;
	memset(&r, 0, sizeof(r));
	r.c = c;
	r.ogg = true;
	r.serial = serial;
	r.end = body + run;
	uint8_t magic[7];
	if (ogg_page(&r, false) && vc_read(&r, magic, 7) == 7 && memcmp(magic, "\x03vorbis", 7) == 0)
		vorbis_comments_parse(&r);
	else
		c->t->damaged = true;

	if (c->t->sample_rate) {
		uint64_t g = ogg_last_granule(c, serial);
		if (g && g / c->t->sample_rate < UINT32_MAX / 1000)
			c->t->duration_ms = (uint32_t)(g * 1000 / c->t->sample_rate);
	}
	if (c->t->duration_ms && c->audio_end > off)
		c->t->bitrate = (uint32_t)((c->audio_end - off) * 8000 / c->t->duration_ms);
}
