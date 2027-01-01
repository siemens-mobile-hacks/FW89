/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"

void rd_init(struct rd *r, const struct tags_io *io) {
	r->io = io;
	r->size = io->size;
	r->base = 0;
	r->len = 0;
	r->io_error = false;
}

static bool rd_fill(struct rd *r, uint64_t off) {
	ssize_t got;
	size_t want = RD_WINDOW;

	if (off >= r->size)
		return false;
	if (r->size - off < want)
		want = (size_t)(r->size - off);
	got = r->io->pread(r->io->ctx, r->buf, want, off);
	if (got < 0) {
		r->io_error = true;
		r->len = 0;
		return false;
	}
	r->base = off;
	r->len = (uint32_t)got;
	return got > 0;
}

size_t rd_read(struct rd *r, uint64_t off, void *dst, size_t n) {
	uint8_t *d = dst;
	size_t done = 0;

	if (off >= r->size)
		return 0;
	if (r->size - off < n)
		n = (size_t)(r->size - off);
	/* Large reads bypass the window. */
	if (n >= RD_WINDOW) {
		ssize_t got = r->io->pread(r->io->ctx, dst, n, off);
		if (got < 0) {
			r->io_error = true;
			return 0;
		}
		return (size_t)got;
	}
	while (done < n) {
		uint64_t at = off + done;
		if (at < r->base || at >= r->base + r->len) {
			if (!rd_fill(r, at))
				break;
		}
		size_t in = (size_t)(r->base + r->len - at);
		size_t k = n - done < in ? n - done : in;
		memcpy(d + done, r->buf + (at - r->base), k);
		done += k;
	}
	return done;
}

bool rd_get(struct rd *r, uint64_t off, void *dst, size_t n) {
	return rd_read(r, off, dst, n) == n;
}

void src_init(struct src *s, struct rd *r, uint64_t pos, uint64_t end, bool unsync) {
	s->rd = r;
	s->pos = pos;
	s->end = end < r->size ? end : r->size;
	s->unsync = unsync;
	s->prev_ff = false;
}

size_t src_read(struct src *s, void *dst, size_t n) {
	uint8_t *d = dst;
	size_t done = 0;

	if (!s->unsync) {
		if (s->pos >= s->end)
			return 0;
		if (s->end - s->pos < n)
			n = (size_t)(s->end - s->pos);
		done = rd_read(s->rd, s->pos, dst, n);
		s->pos += done;
		return done;
	}
	while (done < n && s->pos < s->end) {
		uint8_t b;
		if (!rd_get(s->rd, s->pos, &b, 1))
			break;
		s->pos++;
		if (s->prev_ff && b == 0) {
			s->prev_ff = false;
			continue;
		}
		s->prev_ff = b == 0xFF;
		d[done++] = b;
	}
	return done;
}

bool src_skip(struct src *s, uint64_t n) {
	uint8_t tmp[64];

	if (!s->unsync) {
		if (s->end - s->pos < n) {
			s->pos = s->end;
			return false;
		}
		s->pos += n;
		return true;
	}
	while (n > 0) {
		size_t k = n < sizeof(tmp) ? (size_t)n : sizeof(tmp);
		size_t got = src_read(s, tmp, k);
		if (got == 0)
			return false;
		n -= got;
	}
	return true;
}

char *field_buf(struct tags *t, enum field f, size_t *cap) {
	switch (f) {
		case F_TITLE:
			*cap = sizeof(t->title);
			return t->title;
		case F_ARTIST:
			*cap = sizeof(t->artist);
			return t->artist;
		case F_ALBUM_ARTIST:
			*cap = sizeof(t->album_artist);
			return t->album_artist;
		case F_ALBUM:
			*cap = sizeof(t->album);
			return t->album;
		case F_GENRE:
		default:
			*cap = sizeof(t->genre);
			return t->genre;
	}
}

static bool is_blank(const char *s) {
	for (; *s; s++) {
		if (*s != ' ')
			return false;
	}
	return true;
}

/* Trims in place the spaces at both ends, and what is left of a letter cut at the end. */
void finish_text(char *s) {
	static const char bad[] = "\xEF\xBF\xBD"; /* U+FFFD */
	size_t n = strlen(s), i = 0;

	if (n >= 3 && !memcmp(s + n - 3, bad, 3))
		s[n -= 3] = '\0';
	while (n > 0 && s[n - 1] == ' ')
		s[--n] = '\0';
	while (s[i] == ' ')
		i++;
	if (i)
		memmove(s, s + i, n - i + 1);
}

/* The shortest field a text is cut to: ID3v1's. */
#define CUT_MIN 30

/* The bytes of a UTF-8 letter that lacks its end at the end of s. */
static size_t cut_letter(const uint8_t *s, size_t n) {
	for (size_t k = 1; k <= 3 && k <= n; k++) {
		const uint8_t c = s[n - k];
		if ((c & 0xC0) != 0x80)
			return k < (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : c >= 0xC0 ? 2u : 1u) ? k : 0;
	}
	return 0;
}

enum tx_enc legacy_enc(const struct ctx *c, const uint8_t *s, size_t n) {
	size_t len = 0;

	while (len < n && s[len])
		len++;
	if (len >= CUT_MIN)
		len -= cut_letter(s, len);
	enum tx_enc legacy = c->opt.legacy == TAGS_LEGACY_CP1251 ? TX_CP1251 : TX_LATIN1;
	return c->opt.detect_utf8 ? tx_guess_8bit(s, len, legacy) : legacy;
}

void append_text(
        struct ctx *c, enum field f, enum tx_enc enc, const uint8_t *s, size_t n, bool first) {
	size_t cap;
	char *dst = field_buf(c->t, f, &cap);
	char tmp[TAGS_TEXT_MAX];

	tmp[0] = '\0';
	tx_append_utf8(enc, s, n, tmp, cap);
	finish_text(tmp);
	if (tmp[0] == '\0')
		return;
	if (first) {
		if (dst[0] != '\0')
			return;
		strcpy(dst, tmp);
		return;
	}
	if (dst[0] == '\0') {
		strcpy(dst, tmp);
		return;
	}
	/* "; " then as much of tmp as fits on a code-point boundary. */
	size_t len = strlen(dst);
	if (len + 3 >= cap)
		return;
	strcpy(dst + len, "; ");
	tx_append_utf8(TX_UTF8, (const uint8_t *)tmp, strlen(tmp), dst, cap);
}

void set_text(struct ctx *c, enum field f, enum tx_enc enc, const uint8_t *s, size_t n) {
	size_t cap;
	char *dst = field_buf(c->t, f, &cap);

	if (dst[0] != '\0')
		return;
	tx_append_utf8(enc, s, n, dst, cap);
	finish_text(dst);
	if (is_blank(dst))
		dst[0] = '\0';
}

static unsigned parse_uint(const char **p) {
	unsigned v = 0;
	bool any = false;

	while (**p == ' ')
		(*p)++;
	while (**p >= '0' && **p <= '9') {
		if (v < 100000)
			v = v * 10 + (unsigned)(**p - '0');
		(*p)++;
		any = true;
	}
	return any ? v : 0;
}

void set_number_pair(const char *s, uint16_t *num, uint16_t *total) {
	unsigned n = parse_uint(&s);

	if (*num == 0 && n > 0 && n <= 0xFFFF)
		*num = (uint16_t)n;
	while (*s == ' ')
		s++;
	if (*s == '/') {
		s++;
		n = parse_uint(&s);
		if (total && *total == 0 && n > 0 && n <= 0xFFFF)
			*total = (uint16_t)n;
	}
}

void set_year(struct ctx *c, const char *s) {
	unsigned y = 0;
	int i;

	if (c->t->year)
		return;
	while (*s == ' ')
		s++;
	for (i = 0; i < 4; i++) {
		if (s[i] < '0' || s[i] > '9')
			return;
		y = y * 10 + (unsigned)(s[i] - '0');
	}
	if (y > 0)
		c->t->year = (uint16_t)y;
}

void set_genre_text(struct ctx *c, const char *s) {
	char *g = c->t->genre;
	const char *p = s;

	if (g[0] != '\0')
		return;
	while (*p == ' ')
		p++;
	/* "(17)", "(17)Rock": a refinement after the reference wins; "((" escapes a paren. */
	if (p[0] == '(' && p[1] != '(') {
		const char *q = p + 1;
		const char *name = NULL;
		if (q[0] == 'R' && q[1] == 'X' && q[2] == ')')
			name = "Remix", q += 2;
		else if (q[0] == 'C' && q[1] == 'R' && q[2] == ')')
			name = "Cover", q += 2;
		else {
			const char *d = q;
			unsigned n = parse_uint(&q);
			if (q != d && *q == ')')
				name = id3_genre_name(n);
		}
		if (*q == ')') {
			q++;
			if (*q != '\0') {
				set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)q, strlen(q));
				return;
			}
			if (name)
				set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)name, strlen(name));
			return;
		}
	}
	if (p[0] == '(' && p[1] == '(')
		p++;
	/* A bare number is an ID3v1 index. */
	const char *q = p;
	unsigned n = parse_uint(&q);
	if (q != p && *q == '\0') {
		const char *name = id3_genre_name(n);
		if (name)
			set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)name, strlen(name));
		return;
	}
	set_text(c, F_GENRE, TX_UTF8, (const uint8_t *)p, strlen(p));
}

static bool contains_nocase(const char *s, const char *needle) {
	size_t n = strlen(needle);

	for (; *s; s++) {
		size_t i;
		for (i = 0; i < n; i++) {
			char a = s[i];
			if (a >= 'A' && a <= 'Z')
				a = (char)(a + 32);
			if (a != needle[i])
				break;
		}
		if (i == n)
			return true;
	}
	return false;
}

enum tags_pic_mime mime_from_string(const char *s) {
	if (contains_nocase(s, "png"))
		return TAGS_MIME_PNG;
	if (contains_nocase(s, "jpeg") || contains_nocase(s, "jpg"))
		return TAGS_MIME_JPEG;
	return TAGS_MIME_OTHER;
}

static int type_rank(uint8_t type) {
	switch (type) {
		case 3:
			return 40; /* front cover */
		case 0:
			return 30; /* other */
		case 1:
		case 2:
			return 0; /* file icons */
		default:
			return 20;
	}
}

void offer_picture(struct ctx *c, const struct tags_picture *p, int rank_bonus) {
	struct tags_picture_stream s;
	uint8_t head[8];
	struct tags_picture pic = *p;
	int rank;

	if (pic.length == 0 || pic.length > c->opt.max_picture)
		return;
	tags_picture_open(&s, c->rd.io, &pic);
	if (tags_picture_read(&s, head, sizeof(head)) == (ssize_t)sizeof(head)) {
		if (head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF)
			pic.mime = TAGS_MIME_JPEG;
		else if (memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0)
			pic.mime = TAGS_MIME_PNG;
		else
			pic.mime = TAGS_MIME_OTHER;
	} else {
		return;
	}
	if (pic.mime == TAGS_MIME_OTHER)
		return;
	rank = type_rank(pic.type) * 4 + rank_bonus;
	if (c->t->has_picture && rank <= c->pic_rank)
		return;
	c->t->picture = pic;
	c->t->has_picture = true;
	c->pic_rank = rank;
}

void tags_options_default(struct tags_options *opt) {
	opt->legacy = TAGS_LEGACY_LATIN1;
	opt->detect_utf8 = true;
	opt->max_picture = TAGS_DEFAULT_MAX_PICTURE;
}

const char *tags_format_name(enum tags_format format) {
	static const char *const names[TAGS_FMT_COUNT] = {
	        "unknown",
	        "MP3",
	        "AAC",
	        "M4A",
	        "MP4",
	        "FLAC",
	        "Vorbis",
	        "WAV",
	        "AMR",
	        "AMR-WB",
	        "MIDI",
	        "SRT",
	        "iMelody",
	};
	if ((unsigned)format >= TAGS_FMT_COUNT)
		return names[0];
	return names[format];
}

int tags_read(const struct tags_io *io, const struct tags_options *opt, struct tags *out) {
	struct ctx c;
	uint8_t h[12];
	uint64_t off;

	memset(out, 0, sizeof(*out));
	memset(&c, 0, sizeof(c));
	rd_init(&c.rd, io);
	c.t = out;
	if (opt)
		c.opt = *opt;
	else
		tags_options_default(&c.opt);
	if (c.opt.max_picture == 0)
		c.opt.max_picture = TAGS_DEFAULT_MAX_PICTURE;
	c.audio_end = io->size;

	/* Leading ID3v2 tags first (they wrap every format that carries them), but their fields
	 * are filled after the native tags, which have priority. */
	id3v2_parse_start(&c);
	trailing_scan(&c);
	off = c.id3v2_end;

	memset(h, 0, sizeof(h));
	rd_read(&c.rd, off, h, sizeof(h));
	if (memcmp(h, "fLaC", 4) == 0)
		flac_parse(&c, off);
	else if (memcmp(h, "OggS", 4) == 0)
		ogg_parse(&c, off);
	else if (memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WAVE", 4) == 0)
		wav_parse(&c, off);
	else if (memcmp(h, "#!AMR", 5) == 0)
		amr_parse(&c, off);
	else if (memcmp(h, "MThd", 4) == 0 ||
	         (memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "RMID", 4) == 0))
		midi_parse(&c, off);
	else if (memcmp(h, "SRTF", 4) == 0 || !memcmp(h, "BEGIN:IMELOD", 12))
		srt_parse(&c, off);
	else if (memcmp(h + 4, "ftyp", 4) == 0)
		mp4_parse(&c);
	else if (memcmp(h, "ADIF", 4) == 0)
		adif_parse(&c, off);
	else
		mpeg_parse(&c, off);

	/* Native tags are in; now the leading ID3v2 fills the gaps, then trailing tags. */
	if (c.id3v2_end > 0) {
		uint64_t size;
		uint64_t at = 0;
		int n;
		for (n = 0; n < MAX_ID3V2_CHAIN && at < c.id3v2_end; n++) {
			if (id3v2_parse_at(&c, at, c.id3v2_end, &size) != 0 || size == 0)
				break;
			at += size;
		}
	}
	id3v2_parse_appended(&c);
	id3v1_parse(&c);
	if (!out->duration_ms && c.id3_tlen_ms)
		out->duration_ms = c.id3_tlen_ms;
	if (!out->bitrate && out->duration_ms && c.audio_end > c.id3v2_end)
		out->bitrate = (uint32_t)((c.audio_end - c.id3v2_end) * 8000 / out->duration_ms);
	out->audio_start = c.id3v2_end;
	out->audio_end = c.audio_end > c.id3v2_end ? c.audio_end : c.id3v2_end;

	if (c.rd.io_error)
		return TAGS_ERR_IO;
	if (out->format == TAGS_FMT_UNKNOWN && out->tag_types == 0)
		return TAGS_ERR_FORMAT;
	return TAGS_OK;
}

static ssize_t fd_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	int fd = *(int *)ctx;
	size_t done = 0;

	while (done < n) {
		ssize_t r = pread(fd, (char *)buf + done, n - done, (off_t)(off + done));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			break;
		done += (size_t)r;
	}
	return (ssize_t)done;
}

int tags_read_fd(int fd, const struct tags_options *opt, struct tags *out) {
	struct stat st;
	struct tags_io io;

	if (fstat(fd, &st) != 0) {
		memset(out, 0, sizeof(*out));
		return TAGS_ERR_IO;
	}
	io.pread = fd_pread;
	io.ctx = &fd;
	io.size = (uint64_t)st.st_size;
	return tags_read(&io, opt, out);
}

int tags_read_path(const char *path, const struct tags_options *opt, struct tags *out) {
	int fd = open(path, O_RDONLY);
	int r;

	if (fd < 0) {
		memset(out, 0, sizeof(*out));
		return TAGS_ERR_IO;
	}
	r = tags_read_fd(fd, opt, out);
	close(fd);
	return r;
}

/* Picture streaming. Layers: stored bytes (a file range, continued across Ogg pages), then
 * the coding (unsync or base64), then skip and length. */

static bool ogg_next_run(struct tags_picture_stream *s) {
	uint8_t hdr[27], lace[255];
	unsigned nseg, i;
	uint32_t run = 0;

	if (!s->more)
		return false;
	if (s->io->pread(s->io->ctx, hdr, 27, s->end) != 27)
		return false;
	if (memcmp(hdr, "OggS", 4) != 0 || le32(hdr + 14) != s->pic.ogg_serial || !(hdr[5] & 1))
		return false;
	nseg = hdr[26];
	if (s->io->pread(s->io->ctx, lace, nseg, s->end + 27) != (ssize_t)nseg)
		return false;
	s->more = 1;
	for (i = 0; i < nseg; i++) {
		run += lace[i];
		if (lace[i] < 255) {
			s->more = 0;
			break;
		}
	}
	s->pos = s->end + 27 + nseg;
	s->end = s->pos + run;
	return run > 0 || s->more;
}

/* Next stored byte, or -1. */
static int stored_byte(struct tags_picture_stream *s) {
	while (s->buf_pos >= s->buf_len) {
		if (s->pos >= s->end) {
			if (!s->pic.ogg || !ogg_next_run(s))
				return -1;
			continue;
		}
		uint64_t want = s->end - s->pos;
		if (want > sizeof(s->buf))
			want = sizeof(s->buf);
		ssize_t got = s->io->pread(s->io->ctx, s->buf, (size_t)want, s->pos);
		if (got <= 0) {
			s->failed = true;
			return -1;
		}
		s->pos += (uint64_t)got;
		s->buf_pos = 0;
		s->buf_len = (uint8_t)got;
	}
	return s->buf[s->buf_pos++];
}

static int b64_value(int ch) {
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

/* Next decoded byte, or -1. */
static int decoded_byte(struct tags_picture_stream *s) {
	int b;

	switch (s->pic.coding) {
		case TAGS_PIC_UNSYNC:
			b = stored_byte(s);
			if (b == 0 && s->prev_ff) {
				s->prev_ff = 0;
				b = stored_byte(s);
			}
			s->prev_ff = b == 0xFF;
			return b;
		case TAGS_PIC_BASE64:
			if (s->b64_pos >= s->b64_n) {
				int v[4], k = 0;
				while (k < 4) {
					int ch = stored_byte(s);
					if (ch < 0 || ch == '=')
						break;
					int x = b64_value(ch);
					if (x < 0)
						continue;
					v[k++] = x;
				}
				if (k < 2)
					return -1;
				s->b64_out[0] = (uint8_t)(v[0] << 2 | v[1] >> 4);
				s->b64_n = 1;
				if (k > 2) {
					s->b64_out[1] = (uint8_t)(v[1] << 4 | v[2] >> 2);
					s->b64_n = 2;
				}
				if (k > 3) {
					s->b64_out[2] = (uint8_t)(v[2] << 6 | v[3]);
					s->b64_n = 3;
				}
				s->b64_pos = 0;
			}
			return s->b64_out[s->b64_pos++];
		default:
			return stored_byte(s);
	}
}

void tags_picture_open(
        struct tags_picture_stream *s, const struct tags_io *io, const struct tags_picture *pic) {
	memset(s, 0, sizeof(*s));
	s->io = io;
	s->pic = *pic;
	s->pos = pic->offset;
	s->end = pic->end;
	s->more = pic->ogg_more;
	s->left = pic->length;
	s->skip = pic->skip;
}

ssize_t tags_picture_read(struct tags_picture_stream *s, void *buf, size_t n) {
	uint8_t *d = buf;
	size_t done = 0;

	if (s->failed)
		return -1;
	/* A raw, single-run picture is read directly. */
	if (s->pic.coding == TAGS_PIC_RAW && !s->pic.ogg && s->skip == 0 && s->buf_pos >= s->buf_len) {
		if (n > s->left)
			n = s->left;
		if (n == 0)
			return 0;
		ssize_t got = s->io->pread(s->io->ctx, buf, n, s->pos);
		if (got <= 0) {
			s->failed = true;
			return -1;
		}
		s->pos += (uint64_t)got;
		s->left -= (uint32_t)got;
		return got;
	}
	while (s->skip > 0) {
		if (decoded_byte(s) < 0) {
			s->failed = true;
			return -1;
		}
		s->skip--;
	}
	while (done < n && s->left > 0) {
		int b = decoded_byte(s);
		if (b < 0) {
			s->failed = true;
			return done ? (ssize_t)done : -1;
		}
		d[done++] = (uint8_t)b;
		s->left--;
	}
	return (ssize_t)done;
}
