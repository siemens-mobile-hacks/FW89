/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

/* clang-format off */
static const char *const id3_genres[] = {
	"Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz",
	"Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno",
	"Industrial", "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno",
	"Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical",
	"Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise", "Alternative Rock",
	"Bass", "Soul", "Punk", "Space", "Meditative", "Instrumental Pop", "Instrumental Rock",
	"Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic", "Pop-Folk", "Eurodance",
	"Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap", "Pop/Funk",
	"Jungle", "Native American", "Cabaret", "New Wave", "Psychedelic", "Rave", "Showtunes",
	"Trailer", "Lo-Fi", "Tribal", "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical",
	"Rock & Roll", "Hard Rock", "Folk", "Folk-Rock", "National Folk", "Swing", "Fast Fusion",
	"Bebop", "Latin", "Revival", "Celtic", "Bluegrass", "Avantgarde", "Gothic Rock",
	"Progressive Rock", "Psychedelic Rock", "Symphonic Rock", "Slow Rock", "Big Band", "Chorus",
	"Easy Listening", "Acoustic", "Humour", "Speech", "Chanson", "Opera", "Chamber Music",
	"Sonata", "Symphony", "Booty Bass", "Primus", "Porn Groove", "Satire", "Slow Jam", "Club",
	"Tango", "Samba", "Folklore", "Ballad", "Power Ballad", "Rhythmic Soul", "Freestyle", "Duet",
	"Punk Rock", "Drum Solo", "A Cappella", "Euro-House", "Dance Hall", "Goa", "Drum & Bass",
	"Club-House", "Hardcore", "Terror", "Indie", "BritPop", "Afro-Punk", "Polsk Punk", "Beat",
	"Christian Gangsta Rap", "Heavy Metal", "Black Metal", "Crossover", "Contemporary Christian",
	"Christian Rock", "Merengue", "Salsa", "Thrash Metal", "Anime", "JPop", "Synthpop",
	"Abstract", "Art Rock", "Baroque", "Bhangra", "Big Beat", "Breakbeat", "Chillout",
	"Downtempo", "Dub", "EBM", "Eclectic", "Electro", "Electroclash", "Emo", "Experimental",
	"Garage", "Global", "IDM", "Illbient", "Industro-Goth", "Jam Band", "Krautrock", "Leftfield",
	"Lounge", "Math Rock", "New Romantic", "Nu-Breakz", "Post-Punk", "Post-Rock", "Psytrance",
	"Shoegaze", "Space Rock", "Trop Rock", "World Music", "Neoclassical", "Audiobook",
	"Audio Theatre", "Neue Deutsche Welle", "Podcast", "Indie Rock", "G-Funk", "Dubstep",
	"Garage Rock", "Psybient",
};
/* clang-format on */

const char *id3_genre_name(unsigned index) {
	if (index >= sizeof(id3_genres) / sizeof(id3_genres[0]))
		return NULL;
	return id3_genres[index];
}

/* ID3v1 and v1.1 */

void id3v1_parse(struct ctx *c) {
	uint8_t b[128];
	char tmp[8];

	if (!c->has_id3v1 || !rd_get(&c->rd, c->rd.size - 128, b, sizeof(b)))
		return;
	c->t->tag_types |= TAGS_HAS_ID3V1;
	set_text(c, F_TITLE, legacy_enc(c, b + 3, 30), b + 3, 30);
	set_text(c, F_ARTIST, legacy_enc(c, b + 33, 30), b + 33, 30);
	set_text(c, F_ALBUM, legacy_enc(c, b + 63, 30), b + 63, 30);
	memcpy(tmp, b + 93, 4);
	tmp[4] = '\0';
	set_year(c, tmp);
	if (b[125] == 0 && b[126] != 0 && c->t->track == 0)
		c->t->track = b[126];
	const char *g = id3_genre_name(b[127]);
	if (g)
		set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)g, strlen(g));
}

static bool frame_id_ok(const uint8_t *id, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9')))
			return false;
	}
	return true;
}

void trailing_scan(struct ctx *c) {
	uint64_t end = c->rd.size;
	uint8_t b[32];

	if (end >= 128 && rd_get(&c->rd, end - 128, b, 3) && memcmp(b, "TAG", 3) == 0) {
		c->has_id3v1 = true;
		end -= 128;
		if (end >= 227 && rd_get(&c->rd, end - 227, b, 4) && memcmp(b, "TAG+", 4) == 0)
			end -= 227;
	}
	/* APEv2 footer: skipped, but not counted as audio. */
	if (end >= 32 && rd_get(&c->rd, end - 32, b, 32) && memcmp(b, "APETAGEX", 8) == 0) {
		uint64_t size = le32(b + 12);
		if (le32(b + 20) & 0x80000000u)
			size += 32; /* header present */
		if (size <= end)
			end -= size;
	}
	/* ID3v2.4 appended with a footer. */
	if (end >= 10 && rd_get(&c->rd, end - 10, b, 10) && memcmp(b, "3DI", 3) == 0 && b[3] == 4 &&
	        !((b[6] | b[7] | b[8] | b[9]) & 0x80)) {
		uint64_t size = syncsafe32(b + 6) + 20;
		if (size <= end && end - size >= c->id3v2_end) {
			c->id3v2_tail = end - size;
			end -= size;
		}
	}
	c->audio_end = end;
}

/* A frame's data: a byte source plus how many bytes it still holds. For v2.2/2.3 with
 * tag-level unsynchronisation, sizes count decoded bytes; otherwise stored bytes. */
struct frd {
	struct src *s;
	uint32_t left;
	uint32_t used;
};

static size_t frd_read(struct frd *f, void *dst, size_t n) {
	if (n > f->left)
		n = f->left;
	size_t got = src_read(f->s, dst, n);
	f->left -= (uint32_t)got;
	f->used += (uint32_t)got;
	if (got < n)
		f->left = 0;
	return got;
}

static void frd_skip_rest(struct frd *f) {
	if (f->left)
		src_skip(f->s, f->left);
	f->left = 0;
}

static enum tx_enc id3_enc(const struct ctx *c, uint8_t enc, const uint8_t *s, size_t n) {
	switch (enc) {
		case 1:
			return TX_UTF16;
		case 2:
			return TX_UTF16BE;
		case 3:
			return TX_UTF8;
		default:
			return legacy_enc(c, s, n);
	}
}

/* Decodes the values of a text frame body (after the encoding byte), joined with "; ".
 * Only the first value when first_only. */
static void id3_values(const struct ctx *c, uint8_t enc, const uint8_t *b, size_t n, char *out,
        size_t cap, bool first_only) {
	size_t pos = 0;
	char v[TAGS_TEXT_MAX];

	out[0] = '\0';
	while (pos < n) {
		v[0] = '\0';
		size_t used =
		        tx_append_utf8(id3_enc(c, enc, b + pos, n - pos), b + pos, n - pos, v, sizeof(v));
		if (used == 0)
			break;
		pos += used;
		finish_text(v);
		if (v[0] == '\0')
			continue;
		if (out[0] != '\0') {
			size_t len = strlen(out);
			if (len + 3 >= cap)
				break;
			strcpy(out + len, "; ");
		}
		tx_append_utf8(TX_UTF8, (const uint8_t *)v, strlen(v), out, cap);
		if (first_only)
			break;
	}
}

enum frame_kind {
	K_NONE,
	K_TITLE,
	K_ARTIST,
	K_ALBUM_ARTIST,
	K_ALBUM,
	K_GENRE,
	K_TRACK,
	K_DISC,
	K_YEAR,
	K_LENGTH,
	K_PICTURE,
};

static enum frame_kind frame_kind(const uint8_t *id, int ver) {
	static const struct {
		char v22[4], v23[5];
		enum frame_kind kind;
	} map[] = {
	        {"TT2", "TIT2", K_TITLE},
	        {"TP1", "TPE1", K_ARTIST},
	        {"TP2", "TPE2", K_ALBUM_ARTIST},
	        {"TAL", "TALB", K_ALBUM},
	        {"TCO", "TCON", K_GENRE},
	        {"TRK", "TRCK", K_TRACK},
	        {"TPA", "TPOS", K_DISC},
	        {"TYE", "TYER", K_YEAR},
	        {"", "TDRC", K_YEAR},
	        {"TLE", "TLEN", K_LENGTH},
	        {"PIC", "APIC", K_PICTURE},
	};
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (ver == 2 ? memcmp(id, map[i].v22, 3) == 0 && map[i].v22[0]
		             : memcmp(id, map[i].v23, 4) == 0)
			return map[i].kind;
	}
	return K_NONE;
}

/* Number of decoded bytes in a stored, unsynchronised range. */
static uint64_t unsync_decoded_len(struct rd *r, uint64_t pos, uint64_t end) {
	uint8_t b[256];
	uint64_t n = 0;
	bool prev_ff = false;

	while (pos < end) {
		size_t want = end - pos < sizeof(b) ? (size_t)(end - pos) : sizeof(b);
		size_t got = rd_read(r, pos, b, want);
		if (got == 0)
			break;
		for (size_t i = 0; i < got; i++) {
			if (!(prev_ff && b[i] == 0))
				n++;
			prev_ff = b[i] == 0xFF;
		}
		pos += got;
	}
	return n;
}

static void id3_picture(struct ctx *c, struct frd *f, int ver, uint64_t frame_stored_end,
        bool count_unsync, uint32_t dli) {
	uint8_t enc, type, ch;
	char mime[TAGS_MIME_MAX + 1];
	size_t mlen = 0;
	struct tags_picture p;

	memset(&p, 0, sizeof(p));
	if (frd_read(f, &enc, 1) != 1)
		return;
	if (ver == 2) {
		uint8_t fmt[3];
		if (frd_read(f, fmt, 3) != 3)
			return;
		memcpy(mime, fmt, 3);
		mime[3] = '\0';
		p.source = TAGS_PIC_ID3_PIC;
	} else {
		/* NUL-terminated Latin-1 MIME type. */
		for (;;) {
			if (frd_read(f, &ch, 1) != 1)
				return;
			if (ch == 0)
				break;
			if (mlen < TAGS_MIME_MAX)
				mime[mlen++] = (char)ch;
		}
		mime[mlen] = '\0';
		p.source = TAGS_PIC_ID3_APIC;
	}
	if (frd_read(f, &type, 1) != 1)
		return;
	/* Description, terminated by one NUL (Latin-1, UTF-8) or two (UTF-16, aligned). */
	if (enc == 1 || enc == 2) {
		uint8_t u[2];
		do {
			if (frd_read(f, u, 2) != 2)
				return;
		} while (u[0] || u[1]);
	} else {
		do {
			if (frd_read(f, &ch, 1) != 1)
				return;
		} while (ch);
	}
	p.offset = f->s->pos;
	p.end = frame_stored_end;
	p.coding = f->s->unsync ? TAGS_PIC_UNSYNC : TAGS_PIC_RAW;
	p.type = type;
	p.mime = (uint8_t)mime_from_string(mime);
	if (count_unsync) {
		uint64_t n = dli ? (dli > f->used ? dli - f->used : 0)
		                 : unsync_decoded_len(&c->rd, p.offset, frame_stored_end);
		p.length = n > UINT32_MAX ? 0 : (uint32_t)n;
	} else {
		p.length = f->left;
	}
	offer_picture(c, &p, 0);
}

static void id3_frame(struct ctx *c, struct frd *f, const uint8_t *id, int ver,
        uint64_t frame_stored_end, bool count_unsync, uint32_t dli) {
	enum frame_kind kind = frame_kind(id, ver);
	uint8_t b[TEXT_READ_MAX];
	char v[TAGS_TEXT_MAX];
	size_t n;

	if (kind == K_NONE)
		return;
	if (kind == K_PICTURE) {
		if (!c->t->has_picture || c->pic_rank < 160)
			id3_picture(c, f, ver, frame_stored_end, count_unsync, dli);
		return;
	}
	n = frd_read(f, b, sizeof(b));
	if (n < 2)
		return;
	id3_values(c, b[0], b + 1, n - 1, v, sizeof(v), kind == K_GENRE);
	switch (kind) {
		case K_TITLE:
			set_text(c, F_TITLE, TX_UTF8, (const uint8_t *)v, strlen(v));
			break;
		case K_ARTIST:
			set_text(c, F_ARTIST, TX_UTF8, (const uint8_t *)v, strlen(v));
			break;
		case K_ALBUM_ARTIST:
			set_text(c, F_ALBUM_ARTIST, TX_UTF8, (const uint8_t *)v, strlen(v));
			break;
		case K_ALBUM:
			set_text(c, F_ALBUM, TX_UTF8, (const uint8_t *)v, strlen(v));
			break;
		case K_GENRE:
			set_genre_text(c, v);
			break;
		case K_TRACK:
			set_number_pair(v, &c->t->track, &c->t->track_total);
			break;
		case K_DISC:
			set_number_pair(v, &c->t->disc, &c->t->disc_total);
			break;
		case K_YEAR:
			set_year(c, v);
			break;
		case K_LENGTH: {
			unsigned long ms = 0;
			for (const char *p = v; *p >= '0' && *p <= '9' && ms < 100000000ul; p++)
				ms = ms * 10 + (unsigned long)(*p - '0');
			if (!c->id3_tlen_ms)
				c->id3_tlen_ms = (uint32_t)ms;
			break;
		}
		default:
			break;
	}
}

static bool looks_like_frame_at(struct rd *r, uint64_t at, uint64_t tag_end) {
	uint8_t id[4];

	if (at == tag_end)
		return true;
	if (at + 10 > tag_end)
		return false;
	if (!rd_get(r, at, id, 4))
		return false;
	return id[0] == 0 || frame_id_ok(id, 4);
}

int id3v2_parse_at(struct ctx *c, uint64_t off, uint64_t limit, uint64_t *tag_size) {
	uint8_t h[10];
	int ver;
	uint8_t flags;
	uint64_t tag_end, size;
	struct src s;
	unsigned frames;

	*tag_size = 0;
	if (!rd_get(&c->rd, off, h, 10) || memcmp(h, "ID3", 3) != 0)
		return -1;
	ver = h[3];
	flags = h[5];
	if (ver < 2 || ver > 4 || h[4] == 0xFF || ((h[6] | h[7] | h[8] | h[9]) & 0x80))
		return -1;
	size = syncsafe32(h + 6);
	*tag_size = 10 + size + ((ver == 4 && (flags & 0x10)) ? 10 : 0);
	tag_end = off + 10 + size;
	if (tag_end > limit) {
		c->t->damaged = true;
		tag_end = limit;
	}
	c->t->tag_types |= ver == 2 ? TAGS_HAS_ID3V22 : ver == 3 ? TAGS_HAS_ID3V23 : TAGS_HAS_ID3V24;
	if (ver == 2 && (flags & 0x40))
		return 0; /* v2.2 compression: no known scheme */

	bool tag_unsync = (flags & 0x80) != 0;
	src_init(&s, &c->rd, off + 10, tag_end, tag_unsync && ver < 4);

	if (ver >= 3 && (flags & 0x40)) {
		uint8_t e[4];
		if (src_read(&s, e, 4) != 4)
			return 0;
		if (ver == 3) {
			if (!src_skip(&s, be32(e)))
				return 0;
		} else {
			uint32_t esz = syncsafe32(e);
			if (esz < 6 || !src_skip(&s, esz - 4))
				return 0;
		}
	}

	for (frames = 0; frames < MAX_FRAMES; frames++) {
		uint8_t fh[10];
		size_t hlen = ver == 2 ? 6 : 10;
		uint32_t fsize;
		uint16_t fflags = 0;
		uint64_t data_start;

		if (src_read(&s, fh, hlen) != hlen)
			break;
		if (fh[0] == 0)
			break; /* padding */
		if (!frame_id_ok(fh, ver == 2 ? 3 : 4)) {
			c->t->damaged = true;
			break;
		}
		if (ver == 2) {
			fsize = be24(fh + 3);
		} else if (ver == 3) {
			fsize = be32(fh + 4);
			fflags = be16(fh + 8);
		} else {
			fflags = be16(fh + 8);
			fsize = syncsafe32(fh + 4);
			/* iTunes wrote plain sizes into v2.4 tags. */
			uint32_t plain = be32(fh + 4);
			if ((fh[4] | fh[5] | fh[6] | fh[7]) & 0x80) {
				fsize = plain;
			} else if (plain != fsize && !looks_like_frame_at(&c->rd, s.pos + fsize, tag_end) &&
			           looks_like_frame_at(&c->rd, s.pos + plain, tag_end)) {
				fsize = plain;
			}
		}
		data_start = s.pos;

		if (ver == 4) {
			struct src fs;
			bool funsync = (fflags & 0x0002) || tag_unsync;
			uint64_t fend = data_start + fsize;
			uint32_t dli = 0;
			if (fend > tag_end) {
				c->t->damaged = true;
				fend = tag_end;
			}
			src_init(&fs, &c->rd, data_start, fend, false);
			bool skip = (fflags & 0x000C) != 0; /* compressed or encrypted */
			if (fflags & 0x0040)
				src_skip(&fs, 1);
			if (fflags & 0x0004)
				src_skip(&fs, 1);
			if (fflags & 0x0001) {
				uint8_t d[4];
				if (src_read(&fs, d, 4) == 4)
					dli = syncsafe32(d);
			}
			if (!skip) {
				fs.unsync = funsync;
				struct frd f = {&fs, (uint32_t)(fend - fs.pos), 0};
				id3_frame(c, &f, fh, ver, fend, funsync, dli);
			}
			if (!src_skip(&s, fsize))
				break;
		} else {
			struct frd f = {&s, fsize, 0};
			bool skip = ver == 3 && (fflags & 0x00C0);
			uint8_t group;
			if (ver == 3 && (fflags & 0x0020) && !skip)
				frd_read(&f, &group, 1);
			if (!skip)
				id3_frame(c, &f, fh, ver, tag_end, false, 0);
			frd_skip_rest(&f);
			if (s.pos >= tag_end)
				break;
		}
	}
	if (frames == MAX_FRAMES)
		c->t->damaged = true;
	return 0;
}

void id3v2_parse_start(struct ctx *c) {
	uint64_t at = 0;
	uint8_t h[10];
	int n;

	for (n = 0; n < MAX_ID3V2_CHAIN; n++) {
		if (!rd_get(&c->rd, at, h, 10) || memcmp(h, "ID3", 3) != 0 || h[3] < 2 || h[3] > 4 ||
		        ((h[6] | h[7] | h[8] | h[9]) & 0x80))
			break;
		at += 10 + (uint64_t)syncsafe32(h + 6) + ((h[3] == 4 && (h[5] & 0x10)) ? 10 : 0);
	}
	c->id3v2_end = at < c->rd.size ? at : c->rd.size;
}

void id3v2_parse_appended(struct ctx *c) {
	uint64_t size;

	if (c->id3v2_tail)
		id3v2_parse_at(c, c->id3v2_tail, c->rd.size, &size);
}
