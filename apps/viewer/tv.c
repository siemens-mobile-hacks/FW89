/* SPDX-License-Identifier: MIT */
/* The viewer's logic without the UI (tv.h). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tv.h"

#define NONE UINT64_MAX

/* --- Characters ------------------------------------------------------------------------------ */

/* Windows-1251 from 0x80 to 0xBF; 0xC0-0xFF are U+0410-U+044F; 0x98 is unassigned. */
static const uint16_t cp1251_hi[64] = {0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020,
        0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F, 0x0452, 0x2018,
        0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, '?', 0x2122, 0x0459, 0x203A, 0x045A, 0x045C,
        0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401,
        0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, 0x00B0, 0x00B1, 0x0406, 0x0456,
        0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455,
        0x0457};

/* > 0: a well-formed sequence of that many bytes; 0: well-formed so far but cut by n; -1: not
   UTF-8. */
static int utf8(const uint8_t *p, size_t n, uint32_t *cp) {
	uint8_t b = p[0];
	unsigned len;
	uint8_t lo = 0x80, hi = 0xBF;
	if (b < 0x80) {
		*cp = b;
		return 1;
	}
	if (b >= 0xC2 && b <= 0xDF)
		len = 2;
	else if (b >= 0xE0 && b <= 0xEF)
		len = 3;
	else if (b >= 0xF0 && b <= 0xF4)
		len = 4;
	else
		return -1;
	if (b == 0xE0)
		lo = 0xA0;
	else if (b == 0xED)
		hi = 0x9F;
	else if (b == 0xF0)
		lo = 0x90;
	else if (b == 0xF4)
		hi = 0x8F;
	uint32_t c = b & (0x7F >> len);
	for (unsigned i = 1; i < len; i++) {
		if (i >= n)
			return 0;
		if (p[i] < lo || p[i] > hi)
			return -1;
		lo = 0x80;
		hi = 0xBF;
		c = c << 6 | (p[i] & 0x3F);
	}
	*cp = c;
	return (int)len;
}

static uint16_t unit16(enum tv_enc enc, const uint8_t *p) {
	return enc == TV_UTF16LE ? (uint16_t)(p[0] | p[1] << 8) : (uint16_t)(p[0] << 8 | p[1]);
}

unsigned tv_decode(enum tv_enc enc, const uint8_t *p, size_t n, uint32_t *cp) {
	switch (enc) {
		case TV_CP1251:
			*cp = p[0] < 0x80    ? p[0]
			      : p[0] >= 0xC0 ? 0x0410u + (p[0] - 0xC0u)
			                     : cp1251_hi[p[0] - 0x80];
			return 1;
		case TV_UTF16LE:
		case TV_UTF16BE: {
			if (n < 2) {
				*cp = '?';
				return (unsigned)n;
			}
			uint16_t u = unit16(enc, p);
			if (u >= 0xD800 && u <= 0xDBFF && n >= 4) {
				uint16_t l = unit16(enc, p + 2);
				if (l >= 0xDC00 && l <= 0xDFFF) {
					*cp = 0x10000u + ((uint32_t)(u - 0xD800) << 10) + (l - 0xDC00u);
					return 4;
				}
			}
			*cp = u >= 0xD800 && u <= 0xDFFF ? '?' : u;
			return 2;
		}
		default: {
			int r = utf8(p, n, cp);
			if (r > 0)
				return (unsigned)r;
			*cp = '?';
			return 1;
		}
	}
}

unsigned tv_bom(enum tv_enc enc, const uint8_t *p, size_t n) {
	switch (enc) {
		case TV_UTF8:
			return n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF ? 3 : 0;
		case TV_UTF16LE:
			return n >= 2 && p[0] == 0xFF && p[1] == 0xFE ? 2 : 0;
		case TV_UTF16BE:
			return n >= 2 && p[0] == 0xFE && p[1] == 0xFF ? 2 : 0;
		default:
			return 0;
	}
}

/* --- Detection ------------------------------------------------------------------------------- */

static bool control(uint8_t b) {
	return (b < 0x20 && b != '\t' && b != '\n' && b != '\r' && b != '\f') || b == 0x7F;
}

void tv_detect(const uint8_t *p, size_t n, bool cut, struct tv_detect *out) {
	*out = (struct tv_detect){.text = true, .enc = TV_UTF8};
	static const uint8_t boms[] = {TV_UTF8, TV_UTF16LE, TV_UTF16BE};
	for (unsigned i = 0; i < sizeof(boms); i++) {
		unsigned b = tv_bom((enum tv_enc)boms[i], p, n);
		if (b) {
			out->enc = boms[i];
			out->bom = (uint8_t)b;
			return;
		}
	}
	size_t controls = 0;
	bool valid = true;
	for (size_t i = 0; i < n;) {
		if (!p[i]) {
			out->text = false;
			return;
		}
		controls += control(p[i]);
		if (!valid || p[i] < 0x80) {
			i++;
			continue;
		}
		uint32_t cp;
		int r = utf8(p + i, n - i, &cp);
		if (r == 0) {
			/* Cut by the end of the sample: the rest are its continuation bytes. */
			valid = cut;
			break;
		}
		if (r < 0)
			valid = false;
		i += r > 0 ? (size_t)r : 1;
	}
	/* UTF-8 (ASCII too) may hold a few control bytes (an escape sequence, a DOS end of file);
	   8-bit text is Windows-1251 only without any. */
	if (valid)
		out->text = controls * 64 <= n;
	else if (controls)
		out->text = false;
	else
		out->enc = TV_CP1251;
}

/* --- The window ------------------------------------------------------------------------------ */

int tv_win_open(struct tv_win *w, int fd, uint64_t size) {
	*w = (struct tv_win){.fd = fd, .size = size};
	w->buf = malloc(TV_WIN);
	return w->buf ? 0 : -ENOMEM;
}

void tv_win_close(struct tv_win *w) {
	free(w->buf);
	w->buf = NULL;
	w->len = 0;
}

const uint8_t *tv_win_at(struct tv_win *w, uint64_t off, size_t want, size_t *got) {
	if (off >= w->size)
		return NULL;
	uint64_t need = w->size - off < want ? w->size - off : want;
	if (off < w->base || off + need > w->base + w->len) {
		/* A quarter of the window before off: lines are also looked for backwards. */
		uint64_t base = off > TV_WIN / 4 ? (off - TV_WIN / 4) & ~(uint64_t)511 : 0;
		size_t len = 0;
		while (len < TV_WIN) {
			ssize_t r = pread(w->fd, w->buf + len, TV_WIN - len, (off_t)(base + len));
			if (r < 0) {
				if (errno == EINTR)
					continue;
				w->err = -errno;
				w->len = 0;
				return NULL;
			}
			if (!r)
				break;
			len += (size_t)r;
		}
		w->base = base;
		w->len = len;
		if (off >= base + len) {
			w->err = -EIO;
			return NULL;
		}
	}
	*got = (size_t)(w->base + w->len - off);
	return w->buf + (off - w->base);
}

/* --- Lines ----------------------------------------------------------------------------------- */

void tv_text_init(struct tv_text *t, struct tv_win *w, enum tv_enc enc, int width,
        int (*measure)(void *ctx, const char *utf8, size_t len), void *ctx) {
	memset(t, 0, sizeof(*t));
	t->active_at = NONE;
	t->win = w;
	t->enc = (uint8_t)enc;
	t->width = width;
	t->measure = measure;
	t->ctx = ctx;
	size_t got = 0;
	const uint8_t *p = tv_win_at(w, 0, 4, &got);
	t->start = p ? tv_bom(enc, p, got) : 0;
	int sp = measure(ctx, " ", 1);
	t->tab = 4 * (sp > 0 ? sp : 1);
}

static bool utf16(const struct tv_text *t) {
	return t->enc == TV_UTF16LE || t->enc == TV_UTF16BE;
}

static int byte_at(struct tv_text *t, uint64_t off) {
	size_t got;
	const uint8_t *p = tv_win_at(t->win, off, 1, &got);
	return p ? p[0] : -1;
}

/* The unit (UTF-16) or byte at off; -1 past the end. */
static int32_t unit_at(struct tv_text *t, uint64_t off) {
	if (!utf16(t))
		return byte_at(t, off);
	size_t got;
	const uint8_t *p = tv_win_at(t->win, off, 2, &got);
	return p && got >= 2 ? unit16((enum tv_enc)t->enc, p) : -1;
}

/* The first character boundary at or after block k. */
static uint64_t anchor(struct tv_text *t, uint64_t k) {
	uint64_t a = k * TV_BLOCK;
	if (a <= t->start)
		return t->start;
	if (t->enc == TV_UTF8) {
		for (int i = 0; i < 3; i++) {
			int b = byte_at(t, a);
			if (b < 0 || (b & 0xC0) != 0x80)
				break;
			a++;
		}
	} else if (utf16(t)) {
		a += (a - t->start) & 1;
		int32_t u = unit_at(t, a);
		if (u >= 0xDC00 && u <= 0xDFFF)
			a += 2;
	}
	return a;
}

static uint64_t anchor_at_or_before(struct tv_text *t, uint64_t off) {
	uint64_t k = off / TV_BLOCK, a = anchor(t, k);
	return a > off && k ? anchor(t, k - 1) : a;
}

static uint64_t anchor_after(struct tv_text *t, uint64_t off) {
	uint64_t k = off / TV_BLOCK, a = anchor(t, k);
	return a > off ? a : anchor(t, k + 1);
}

/* The last place in (lo, x] that a line end starts a line at (after LF, FF, CR LF or a lone CR),
   or NONE; x - lo < TV_WIN / 2. */
static uint64_t last_break(struct tv_text *t, uint64_t lo, uint64_t x) {
	unsigned step = utf16(t) ? 2 : 1;
	size_t got;
	tv_win_at(t->win, lo, (size_t)(x - lo) + 4, &got);
	for (uint64_t q = utf16(t) ? x - ((x - t->start) & 1) : x; q >= lo + step; q -= step) {
		int32_t c = unit_at(t, q - step);
		if (c == '\n' || c == '\f' || (c == '\r' && unit_at(t, q) != '\n'))
			return q;
	}
	return NONE;
}

/* Whether the anchor a cuts lines: no line end in the TV_BLOCK bytes before it. */
static bool active(struct tv_text *t, uint64_t a) {
	if (a < t->start + TV_BLOCK)
		return false;
	if (t->active_at != a) {
		t->active_at = a;
		t->active = last_break(t, a - TV_BLOCK, a) == NONE;
	}
	return t->active;
}

/* The last place at or before x where a line starts other than by a wrap: after a line end, at
   an active anchor, or at the start. */
static uint64_t para_start(struct tv_text *t, uint64_t x) {
	uint64_t a = anchor_at_or_before(t, x);
	bool far = a >= t->start + TV_BLOCK;
	uint64_t b = last_break(t, far ? a - TV_BLOCK : t->start, x);
	/* A line end after a - TV_BLOCK also means a is not active. */
	if (b != NONE)
		return b;
	return far ? a : t->start;
}

static int char_width(struct tv_text *t, uint32_t cp, const char *u, size_t n) {
	uint32_t *slot = &t->cache[cp & 255];
	if (*slot && *slot >> 8 == cp)
		return (int)(*slot & 255);
	int w = t->measure(t->ctx, u, n);
	w = w < 0 ? 0 : w > 255 ? 255 : w;
	*slot = cp << 8 | (uint32_t)w;
	return w;
}

static size_t encode(uint32_t cp, char *u) {
	if (cp < 0x80) {
		u[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		u[0] = (char)(0xC0 | cp >> 6);
		u[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		u[0] = (char)(0xE0 | cp >> 12);
		u[1] = (char)(0x80 | (cp >> 6 & 0x3F));
		u[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	u[0] = (char)(0xF0 | cp >> 18);
	u[1] = (char)(0x80 | (cp >> 12 & 0x3F));
	u[2] = (char)(0x80 | (cp >> 6 & 0x3F));
	u[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

size_t tv_encode(enum tv_enc enc, uint32_t cp, uint8_t *out) {
	if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
		return 0;
	if (enc == TV_UTF8)
		return encode(cp, (char *)out);
	if (enc == TV_CP1251) {
		if (cp < 128)
			*out = cp;
		else if (cp >= 0x410 && cp <= 0x44f)
			*out = cp - 0x410 + 192;
		else {
			for (unsigned i = 0; i < 64; i++)
				if (cp1251_hi[i] == cp) {
					*out = i + 128;
					return 1;
				}
			return 0;
		}
		return 1;
	}
	bool be = enc == TV_UTF16BE;
	unsigned a = cp < 65536 ? cp : 0xd800 + ((cp - 65536) >> 10);
	out[be] = a;
	out[!be] = a >> 8;
	if (cp < 65536)
		return 2;
	unsigned b = 0xdc00 + (cp & 1023);
	out[2 + be] = b;
	out[2 + !be] = b >> 8;
	return 4;
}

static bool in_view(const struct tv_text *t, int x, int w) {
	return !t->nowrap || (x >= t->skip && x + w <= t->skip + t->width);
}

uint64_t tv_line(struct tv_text *t, uint64_t off, char *out) {
	char scratch[TV_LINE];
	char *o = out ? out : scratch;
	uint64_t end = anchor_after(t, off), p = off, brk = 0;
	if (!active(t, end))
		end = t->win->size;
	size_t len = 0, brk_len = 0;
	int x = 0, sp = 0;
	if (end > t->win->size)
		end = t->win->size;
	/* No line spans an anchor; the bound only stops a run of characters that take no room. */
	while (p < end && p - off < TV_BLOCK) {
		size_t got;
		const uint8_t *s = tv_win_at(t->win, p, 8, &got);
		if (!s) {
			p = t->win->size;
			break;
		}
		uint32_t cp;
		unsigned n =
		        tv_decode((enum tv_enc)t->enc, s, got < end - p ? got : (size_t)(end - p), &cp);
		if (cp == '\n' || cp == '\f') {
			p += n;
			break;
		}
		if (cp == '\r') {
			p += n;
			if (p < end && unit_at(t, p) == '\n')
				p += utf16(t) ? 2 : 1;
			break;
		}
		if (cp == 0xFEFF) {
			p += n;
			continue;
		}
		if (cp == '\t') {
			if (!sp)
				sp = char_width(t, ' ', " ", 1);
			int stop = (x / t->tab + 1) * t->tab;
			if (!t->nowrap && stop > t->width && x > 0)
				break;
			while (x < stop && (t->nowrap || len < TV_LINE - 1)) {
				if (len < TV_LINE - 1 && in_view(t, x, sp))
					o[len++] = ' ';
				x += sp > 0 ? sp : 1;
			}
			p += n;
			brk = p;
			brk_len = len;
			continue;
		}
		if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0))
			cp = '?';
		char u[4];
		size_t ul = encode(cp, u);
		int w = char_width(t, cp, u, ul);
		if (t->nowrap) {
			if (len + ul <= TV_LINE - 1 && in_view(t, x, w)) {
				memcpy(o + len, u, ul);
				len += ul;
			}
			x += w;
			p += n;
			continue;
		}
		if (x + w > t->width && p > off) {
			if (cp == ' ')
				p += n;
			else if (brk > off) {
				p = brk;
				len = brk_len;
			}
			break;
		}
		if (len + ul > TV_LINE - 1)
			break;
		memcpy(o + len, u, ul);
		len += ul;
		x += w;
		p += n;
		if (cp == ' ') {
			brk = p;
			brk_len = len;
		}
	}
	o[len] = '\0';
	t->line_w = x;
	return p;
}

#define BACK_MAX 64

uint64_t tv_back(struct tv_text *t, uint64_t off, unsigned n) {
	uint64_t ring[BACK_MAX], cur = off;
	if (n > BACK_MAX)
		n = BACK_MAX;
	while (n && cur > t->start) {
		uint64_t ps = para_start(t, cur - 1), s = ps;
		unsigned count = 0;
		while (s < cur) {
			ring[count++ % n] = s;
			uint64_t next = tv_line(t, s, NULL);
			if (next <= s)
				break;
			s = next;
		}
		if (count >= n)
			return ring[(count - n) % n];
		n -= count;
		cur = ps;
	}
	return t->start;
}

uint64_t tv_line_of(struct tv_text *t, uint64_t off) {
	if (off <= t->start)
		return t->start;
	if (off >= t->win->size)
		return tv_back(t, t->win->size, 1);
	uint64_t s = para_start(t, off);
	for (;;) {
		uint64_t next = tv_line(t, s, NULL);
		if (next > off || next <= s)
			return s;
		s = next;
	}
}

/* --- Hex ------------------------------------------------------------------------------------- */

void tv_hex_layout(struct tv_hex *h, uint64_t size, unsigned cols) {
	unsigned d = 1;
	for (uint64_t v = size ? size - 1 : 0; v >= 16; v >>= 4)
		d++;
	h->digits = d < 4 ? 4 : (d + 1) & ~1u;
	for (h->bytes = 16; h->bytes > 1 && tv_hex_cells(h) > cols; h->bytes /= 2)
		;
}

unsigned tv_hex_cells(const struct tv_hex *h) {
	return h->digits + 4 * h->bytes + 1;
}

void tv_hex_row(const struct tv_hex *h, uint64_t off, const uint8_t *p, size_t n, char *offs,
        char *hex, char *chars) {
	static const char digit[] = "0123456789abcdef";
	for (unsigned i = 0; i < h->digits; i++)
		offs[i] = digit[off >> 4 * (h->digits - 1 - i) & 15];
	offs[h->digits] = '\0';
	chars[0] = ' ';
	for (unsigned i = 0; i < h->bytes; i++) {
		bool have = i < n;
		hex[3 * i] = ' ';
		hex[3 * i + 1] = have ? digit[p[i] >> 4] : ' ';
		hex[3 * i + 2] = have ? digit[p[i] & 15] : ' ';
		chars[1 + i] = !have ? ' ' : p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '.';
	}
	hex[3 * h->bytes] = '\0';
	chars[1 + h->bytes] = '\0';
}
