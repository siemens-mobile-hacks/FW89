/* SPDX-License-Identifier: MIT */
/* Read one page at a time, following the page tree and painting in content order. */
#include <fw89/system/app.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/app.h>
#include "pdf.h"
#include "pdfdraw.h"

#define FILE_LIMIT   (6 * 1024 * 1024)
#define STREAM_LIMIT (512 * 1024)
#define TEXT_LIMIT   32768
#define OBJECT_LIMIT 32768
#define PAGE_LIMIT   2048

struct span {
	const unsigned char *p, *end;
};
struct object {
	unsigned id;
	size_t at; /* in the file; for one in an object stream, where the stream is */
	struct span dict, stream;
	unsigned char *owned;
};
struct pdf {
	unsigned char *data;
	struct object *objects;
	unsigned n, count;
	size_t expanded;
	unsigned page[PAGE_LIMIT];
};

static bool equal(struct span s, const char *str) {
	return s.p && (size_t)(s.end - s.p) == strlen(str) && !memcmp(s.p, str, strlen(str));
}
static void skip(struct span *s) {
	while (s->p < s->end) {
		if (*s->p == '%') {
			while (s->p < s->end && *s->p != '\r' && *s->p != '\n')
				s->p++;
		} else if (*s->p <= 32)
			s->p++;
		else
			break;
	}
}
static struct span token(struct span *s) {
	skip(s);
	const unsigned char *p = s->p;
	if (p == s->end)
		return (struct span){0};
	int c = *s->p++;
	if (c == '(') {
		unsigned depth = 1;
		while (s->p < s->end && depth) {
			int x = *s->p++;
			if (x == '\\' && s->p < s->end)
				s->p++;
			else if (x == '(')
				depth++;
			else if (x == ')')
				depth--;
		}
	} else if ((c == '<' || c == '>') && s->p < s->end && *s->p == c)
		s->p++;
	else if (c == '<') {
		while (s->p < s->end && *s->p++ != '>') {
		}
	} else if (!strchr("[])>", c)) {
		while (s->p < s->end && *s->p > 32 && !strchr("()<>[]/%", *s->p))
			s->p++;
	}
	return (struct span){p, s->p};
}
static int number(struct span s) {
	if (!s.p)
		return -1;
	int n = 0;
	while (s.p < s.end) {
		int c = *s.p++;
		if (c < '0' || c > '9' || n > 10000000)
			return -1;
		n = n * 10 + c - '0';
	}
	return n;
}
static struct span after(struct span s, const char *key) {
	struct span t;
	while ((t = token(&s)).p)
		if (equal(t, key))
			return s;
	return (struct span){0};
}
static struct span value(struct span s, const char *key) {
	s = after(s, key);
	return s.p ? token(&s) : (struct span){0};
}
static int compare(const void *a, const void *b) {
	const struct object *x = a, *y = b;
	if (x->id != y->id)
		return (int)x->id - (int)y->id;
	return x->at < y->at ? -1 : x->at > y->at;
}
/* The last version: an edited file has the new objects after the old ones, with the same id. */
static const struct object *lookup(const struct pdf *d, unsigned id) {
	unsigned lo = 0, hi = d->n;
	while (lo < hi) {
		unsigned mid = lo + (hi - lo) / 2;
		if (d->objects[mid].id <= id)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo && d->objects[lo - 1].id == id ? &d->objects[lo - 1] : NULL;
}
static int reference(struct span *s) {
	int id = number(token(s));
	if (id <= 0 || number(token(s)) < 0 || !equal(token(s), "R"))
		return -1;
	return id;
}
/* Nested dictionaries can have a /Type of their own before the page type. */
static struct span object_type(struct span dict) {
	unsigned depth = 0;
	struct span t;
	while ((t = token(&dict)).p) {
		if (equal(t, "<<"))
			depth++;
		else if (equal(t, ">>") && depth)
			depth--;
		else if (depth == 1 && equal(t, "/Type"))
			return token(&dict);
	}
	return (struct span){0};
}

static bool pages(struct pdf *d, int id, unsigned depth, unsigned *budget) {
	if (id < 1 || depth > 24 || !*budget)
		return false;
	(*budget)--;
	const struct object *o = lookup(d, (unsigned)id);
	if (!o)
		return false;
	if (equal(object_type(o->dict), "/Page")) {
		if (d->count == PAGE_LIMIT)
			return false;
		d->page[d->count++] = (unsigned)id;
		return true;
	}
	struct span kids = after(o->dict, "/Kids"), ref = kids;
	/* The array can be an object of its own, but not one that refers to another. */
	int list = kids.p ? reference(&ref) : -1;
	const struct object *l = list > 0 ? lookup(d, (unsigned)list) : NULL;
	if (l && !l->stream.p)
		kids = l->dict;
	if (!kids.p || !equal(token(&kids), "["))
		return false;
	for (;;) {
		skip(&kids);
		if (kids.p == kids.end)
			return false;
		if (*kids.p == ']')
			return true;
		if (!pages(d, reference(&kids), depth + 1, budget))
			return false;
	}
}

static bool filter_is(const struct object *o, const char *name) {
	struct span s = after(o->dict, "/Filter");
	if (!s.p)
		return false;
	struct span t = token(&s);
	if (equal(t, "["))
		t = token(&s);
	return equal(t, name);
}

/* A five-character group encodes four bytes. A final partial group is padded with 'u'. */
static size_t ascii85(struct span s, unsigned char *out) {
	size_t n = 0;
	unsigned digits = 0;
	uint64_t acc = 0;
	while (s.p < s.end) {
		unsigned c = *s.p++;
		if (c <= 32)
			continue;
		if (c == '~' && s.p < s.end && *s.p == '>') {
			if (!digits)
				return n;
			if (digits == 1)
				return 0;
			for (unsigned i = digits; i < 5; i++)
				acc = acc * 85 + 84;
		} else if (c == 'z' && !digits)
			digits = 5;
		else if (c >= '!' && c <= 'u') {
			acc = acc * 85 + c - '!';
			if (++digits < 5)
				continue;
		} else
			return 0;
		if (acc > UINT32_MAX || n > STREAM_LIMIT - 4)
			return 0;
		for (unsigned i = 0; i < digits - 1; i++)
			out[n++] = (unsigned char)(acc >> (24 - 8 * i));
		if (digits < 5)
			return n;
		digits = 0;
		acc = 0;
	}
	return 0;
}

/* PDF LZW codes are packed most significant bit first. */
struct dictionary {
	uint16_t prefix[4096];
	unsigned char suffix[4096], stack[4096];
};
static size_t lzw(struct span b, unsigned char *out, size_t limit, unsigned early) {
	struct dictionary *d = malloc(sizeof(*d));
	if (!d)
		return 0;
	unsigned next = 258, width = 9, prev = 0, first = 0, bits = 0, word = 0;
	size_t n = 0;
	bool have = false;
	for (;;) {
		while (bits < width) {
			if (b.p == b.end)
				goto bad;
			word = (word << 8) | *b.p++;
			bits += 8;
		}
		bits -= width;
		unsigned code = (word >> bits) & ((1u << width) - 1);
		if (code == 257)
			break;
		if (code == 256) {
			next = 258;
			width = 9;
			have = false;
			continue;
		}
		if (code > next || (!have && code >= 256))
			goto bad;
		unsigned k = code, depth = 0;
		if (k == next) {
			d->stack[depth++] = (unsigned char)first;
			k = prev;
		}
		while (k >= 258) {
			if (depth >= 4095 || k >= next)
				goto bad;
			d->stack[depth++] = d->suffix[k];
			k = d->prefix[k];
		}
		if (n + depth >= limit)
			goto bad;
		out[n++] = (unsigned char)(first = k);
		while (depth)
			out[n++] = d->stack[--depth];
		if (have && next < 4096) {
			d->prefix[next] = (uint16_t)prev;
			d->suffix[next++] = (unsigned char)first;
			if (width < 12 && next + early == (1u << width))
				width++;
		}
		prev = code;
		have = true;
	}
	free(d);
	return n;
bad:
	free(d);
	return 0;
}

/* Match the parameters to the compression filter, skipping an optional ASCII85 stage. */
static bool parameters(struct span dict, bool second, struct span *params) {
	struct span s = after(dict, "/DecodeParms");
	if (!s.p)
		return true;
	struct span t = token(&s);
	bool array = equal(t, "[");
	if (array)
		t = token(&s);
	for (;;) {
		if (equal(t, "<<")) {
			struct span start = s;
			unsigned depth = 1;
			while (depth) {
				t = token(&s);
				if (!t.p)
					return false;
				if (equal(t, "<<"))
					depth++;
				else if (equal(t, ">>"))
					depth--;
			}
			*params = (struct span){start.p, t.p};
		} else if (equal(t, "null"))
			*params = (struct span){0};
		else
			return false;
		if (!second || !array)
			return true;
		second = false;
		t = token(&s);
	}
}

static int parameter(struct span params, const char *key, int fallback) {
	struct span v = value(params, key);
	return v.p ? number(v) : fallback;
}

static int paeth(int a, int b, int c) {
	int da = abs(b - c), db = abs(a - c), dc = abs(a + b - 2 * c);
	return da <= db && da <= dc ? a : db <= dc ? b : c;
}

/* PNG rows carry a filter byte. Compact them in place as we reconstruct each row.
 * TIFF horizontal differencing works per sample, so only accept byte samples there. */
static long unfilter(unsigned char *p, long n, struct span params) {
	int pred = parameter(params, "/Predictor", 1);
	if (pred == 1)
		return n;
	int cols = parameter(params, "/Columns", 1);
	int colors = parameter(params, "/Colors", 1);
	int bits = parameter(params, "/BitsPerComponent", 8);
	if (cols < 1 || cols > STREAM_LIMIT || colors < 1 || colors > 32 ||
	        (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16))
		return 0;
	bool png = pred >= 10 && pred <= 15;
	if (!png && (pred != 2 || bits != 8))
		return 0;
	int width = (cols * colors * bits + 7) / 8, step = (colors * bits + 7) / 8;
	if (n % (width + png))
		return 0;
	long out = 0;
	for (long in = 0; in < n;) {
		int f = png ? p[in++] : 1;
		if (f > 4)
			return 0;
		for (int x = 0; x < width; x++) {
			int a = x >= step ? p[out - step] : 0;
			int b = out >= width ? p[out - width] : 0;
			int c = x >= step && out >= width ? p[out - width - step] : 0;
			int base = f == 4 ? paeth(a, b, c) : f == 3 ? (a + b) / 2 : f == 2 ? b : f == 1 ? a : 0;
			p[out++] = (unsigned char)(p[in++] + base);
		}
	}
	return out;
}

static struct span decode_stream(
        const struct object *o, unsigned char **owned, size_t limit, bool *jpeg) {
	struct span b = o->stream, filters = after(o->dict, "/Filter");
	if (!b.p || !filters.p)
		return b;
	struct span f = token(&filters);
	bool array = equal(f, "[");
	if (array)
		f = token(&filters);
	bool armored = equal(f, "/ASCII85Decode");
	if (armored) {
		*owned = malloc(STREAM_LIMIT);
		if (!*owned)
			return (struct span){0};
		size_t len = ascii85(b, *owned);
		if (!len)
			return (struct span){0};
		b = (struct span){*owned, *owned + len};
		if (!array || equal((f = token(&filters)), "]"))
			return b;
	}
	if (jpeg && equal(f, "/DCTDecode")) {
		*jpeg = true;
		return b;
	}
	bool use_lzw = equal(f, "/LZWDecode");
	if (!use_lzw && (!equal(f, "/FlateDecode") || b.end - b.p <= 6))
		return (struct span){0};
	struct span params = {0};
	if (!parameters(o->dict, armored, &params))
		return (struct span){0};
	unsigned char *p = malloc(limit);
	if (!p)
		return (struct span){0};
	/* The SDK accepts raw deflate, without the zlib header. */
	long n = use_lzw ? (long)lzw(b, p, limit, !equal(value(params, "/EarlyChange"), "0"))
	                 : fw89_inflate(p, limit, b.p + 2, (size_t)(b.end - b.p) - 2);
	if (n > 0 && params.p)
		n = unfilter(p, n, params);
	if (n <= 0) {
		free(p);
		return (struct span){0};
	}
	free(*owned);
	unsigned char *small = realloc(p, (size_t)n);
	*owned = small ? small : p;
	return (struct span){*owned, *owned + n};
}

static struct span decode(const struct object *o, unsigned char **owned) {
	return decode_stream(o, owned, STREAM_LIMIT, NULL);
}

static struct object *append(struct pdf *d) {
	if (d->n == OBJECT_LIMIT)
		return NULL;
	if (!d->n || (d->n >= 64 && !(d->n & (d->n - 1)))) {
		void *p = realloc(d->objects, (d->n ? d->n * 2 : 64) * sizeof(*d->objects));
		if (!p)
			return NULL;
		d->objects = p;
	}
	return &d->objects[d->n++];
}

static bool unpack(struct pdf *d, struct object *o) {
	int first = number(value(o->dict, "/First")), n = number(value(o->dict, "/N"));
	struct span data = decode(o, &o->owned);
	if (!data.p || first < 0 || first > data.end - data.p || n < 1 || n > OBJECT_LIMIT)
		return false;
	if (o->owned) {
		d->expanded += (size_t)(data.end - data.p);
		if (d->expanded > 2 * 1024 * 1024)
			return false;
	}
	struct span header = {data.p, data.p + first};
	const unsigned char *base = header.end;
	size_t at = o->at;
	for (int i = 0; i < n; i++) {
		int id = number(token(&header)), offset = number(token(&header));
		if (id <= 0 || offset < 0 || offset >= data.end - base)
			return false;
		if (i) {
			if (base + offset <= d->objects[d->n - 1].dict.p)
				return false;
			d->objects[d->n - 1].dict.end = base + offset;
		}
		struct object *obj = append(d);
		if (!obj)
			return false;
		*obj = (struct object){.id = (unsigned)id, .at = at, .dict = {base + offset, data.end}};
	}
	return true;
}

static bool index_pdf(struct pdf *d, struct span s) {
	int root = -1;
	struct span t;
	while ((t = token(&s)).p) {
		if (equal(t, "/Encrypt")) {
			errno = ENOTSUP;
			return false;
		}
		int id = number(t);
		if (id <= 0)
			continue;
		struct span rest = s;
		if (number(token(&rest)) < 0 || !equal(token(&rest), "obj"))
			continue;
		struct object *o = append(d);
		if (!o)
			return false;
		*o = (struct object){.id = (unsigned)id, .at = (size_t)(rest.p - d->data), .dict = rest};
		s = rest;
		while ((t = token(&s)).p && !equal(t, "stream") && !equal(t, "endobj")) {
		}
		if (!t.p)
			return false;
		o->dict.end = t.p;
		if (!equal(t, "stream"))
			continue;
		/* A cross-reference stream is the trailer too. */
		if (equal(object_type(o->dict), "/XRef") && after(o->dict, "/Encrypt").p) {
			errno = ENOTSUP;
			return false;
		}
		if (s.p < s.end && *s.p == '\r')
			s.p++;
		if (s.p < s.end && *s.p == '\n')
			s.p++;
		const unsigned char *start = s.p;
		int len = number(value(o->dict, "/Length"));
		if (len >= 0 && s.end - s.p >= len) {
			rest = s;
			rest.p += len;
			if (equal(token(&rest), "endstream"))
				s.p += len;
		}
		if (s.p == start) {
			while (s.end - s.p >= 9 && memcmp(s.p, "endstream", 9))
				s.p++;
			if (s.end - s.p < 9)
				return false;
		}
		o->stream = (struct span){start, s.p};
		if (!equal(token(&s), "endstream"))
			return false;
	}
	if (!d->n)
		return false;
	unsigned outer = d->n;
	for (unsigned i = 0; i < outer; i++)
		if (equal(object_type(d->objects[i].dict), "/ObjStm") && !unpack(d, &d->objects[i]))
			return false;
	qsort(d->objects, d->n, sizeof(*d->objects), compare);
	size_t newest = 0;
	for (unsigned i = 0; i < d->n; i++) {
		const struct object *o = &d->objects[i];
		if (o->at >= newest && lookup(d, o->id) == o && equal(object_type(o->dict), "/Catalog")) {
			struct span ref = after(o->dict, "/Pages");
			if (ref.p) {
				root = reference(&ref);
				newest = o->at;
			}
		}
	}
	unsigned budget = d->n;
	return pages(d, root, 0, &budget) && d->count;
}

struct pdf *pdf_open(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	struct pdf *d = calloc(1, sizeof(*d));
	errno = 0;
	long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
	if (!d)
		errno = ENOMEM;
	else if (n > FILE_LIMIT)
		errno = EFBIG;
	else if (n >= 5 && !(d->data = malloc((size_t)n)))
		errno = ENOMEM;
	else if (n >= 5 && !fseek(f, 0, SEEK_SET) && fread(d->data, 1, (size_t)n, f) == (size_t)n &&
	         !memcmp(d->data, "%PDF-", 5) && index_pdf(d, (struct span){d->data, d->data + n})) {
		fclose(f);
		return d;
	}
	int err = errno;
	pdf_close(d);
	fclose(f);
	errno = err ? err : EINVAL;
	return NULL;
}
void pdf_close(struct pdf *d) {
	if (d) {
		for (unsigned i = 0; i < d->n; i++)
			free(d->objects[i].owned);
		free(d->data);
		free(d->objects);
		free(d);
	}
}
unsigned pdf_pages(const struct pdf *d) {
	return d ? d->count : 0;
}

static struct span dictionary(const struct pdf *d, struct span dict, const char *key) {
	struct span s = after(dict, key);
	if (!s.p)
		return s;
	struct span at = s;
	if (equal(token(&at), "<<"))
		return s;
	int id = reference(&s);
	const struct object *o = id > 0 ? lookup(d, (unsigned)id) : NULL;
	return o ? o->dict : (struct span){0};
}

static struct span resources(const struct pdf *d, const struct object *page) {
	for (unsigned depth = 0; page && depth < 24; depth++) {
		struct span r = dictionary(d, page->dict, "/Resources");
		if (r.p)
			return r;
		struct span parent = after(page->dict, "/Parent");
		if (!parent.p)
			break;
		int id = reference(&parent);
		page = id > 0 ? lookup(d, (unsigned)id) : NULL;
	}
	return (struct span){0};
}

#define MAP_SIZE 4096
#define FONTS    16
struct cmap {
	char name[48];
	const unsigned char *scope;
	bool wide;
	uint16_t *unicode;
	unsigned used; /* in tokens of the page */
	unsigned held; /* by the forms that set it again at their end */
};
/* A text object can go on in the page's next stream. */
struct place {
	bool in, positioned, baseline;
	int last_x, last_y;
};
struct text {
	const struct pdf *doc;
	struct span fonts;
	const struct fw89_picture_options *box;
	struct drawing *draw;
	unsigned objects, tokens;
	struct cmap cache[FONTS], *font;
	struct place at;
	char *buf;
	unsigned n;
};
static void put(struct text *t, unsigned c) {
	/* Ligatures as their letters: what reads the text needs no glyphs for them. */
	static const char *const ligatures[] = {"ff", "fi", "fl", "ffi", "ffl"};
	if (c >= 0xFB00 && c <= 0xFB04) {
		for (const char *l = ligatures[c - 0xFB00]; *l; l++)
			put(t, (unsigned char)*l);
		return;
	}
	if (t->draw && c >= 32)
		draw_glyph(t->draw, c);
	if (t->n > TEXT_LIMIT - 4 || !c)
		return;
	if (c < 128)
		t->buf[t->n++] = (char)c;
	else {
		if (c >= 2048) {
			t->buf[t->n++] = (char)(224 | (c >> 12));
			t->buf[t->n++] = (char)(128 | ((c >> 6) & 63));
		} else
			t->buf[t->n++] = (char)(192 | (c >> 6));
		t->buf[t->n++] = (char)(128 | (c & 63));
	}
}
static int byte(struct span *s, bool hex) {
	if (s->p >= s->end)
		return -1;
	if (hex) {
		int n = 0, i = 0;
		while (i < 2 && s->p < s->end) {
			int c = tolower(*s->p++);
			if (isspace(c))
				continue;
			if (!isxdigit(c))
				return -1;
			n = n * 16 + (isdigit(c) ? c - '0' : c - 'a' + 10);
			i++;
		}
		return i == 2 ? n : i ? n * 16 : -1;
	}
	int c = *s->p++;
	if (c != '\\' || s->p == s->end)
		return c;
	c = *s->p++;
	if (c >= '0' && c <= '7') {
		c -= '0';
		for (int i = 0; i < 2 && s->p < s->end && *s->p >= '0' && *s->p <= '7'; i++)
			c = c * 8 + *s->p++ - '0';
		return c & 255;
	}
	if (c == '\n' || c == '\r') {
		if (c == '\r' && s->p < s->end && *s->p == '\n')
			s->p++;
		return -2;
	}
	return c == 'n' || c == 'r' ? '\n' : c == 't' ? ' ' : c;
}
static int hex_code(struct span token_value) {
	if (!token_value.p || *token_value.p != '<' || token_value.end - token_value.p < 4 ||
	        token_value.end - token_value.p > 6)
		return -1;
	token_value.p++;
	token_value.end--;
	int a = byte(&token_value, true);
	if (a < 0 || token_value.p == token_value.end)
		return a;
	int b = byte(&token_value, true);
	return b < 0 ? -1 : a * 256 + b;
}

/* Common ToUnicode mappings. Retain only small glyph IDs and single BMP characters. */
static void mapping(struct cmap *font, struct span stream) {
	struct span t;
	bool range = false, active = false;
	unsigned budget = MAP_SIZE * 2;
	while ((t = token(&stream)).p && budget) {
		if (equal(t, "beginbfchar") || equal(t, "beginbfrange")) {
			active = true;
			range = equal(t, "beginbfrange");
			continue;
		}
		if (equal(t, "endbfchar") || equal(t, "endbfrange"))
			active = false;
		if (!active)
			continue;
		int first = hex_code(t);
		int last = range ? hex_code(token(&stream)) : first;
		struct span dst = token(&stream);
		if (first < 0 || last < first)
			continue;
		font->wide = t.end - t.p > 4;
		bool array = equal(dst, "[");
		int code = hex_code(dst);
		for (int i = first; i <= last && budget; i++, budget--) {
			if (array)
				code = hex_code(token(&stream));
			if (i < MAP_SIZE && code > 0 && code <= 65535)
				font->unicode[i] = (uint16_t)code;
			if (code >= 0)
				code++;
		}
		if (array)
			token(&stream);
	}
}

static struct cmap *select_font(struct text *t, struct span name) {
	if (!name.p || *name.p != '/' || !t->fonts.p || name.end - name.p >= 48)
		return NULL;
	struct cmap *font = NULL;
	for (struct cmap *c = t->cache; c < t->cache + FONTS; c++) {
		if (t->fonts.p == c->scope && equal(name, c->name)) {
			c->used = t->tokens;
			return c;
		}
		if (!c->held && (!font || c->used < font->used))
			font = c;
	}
	if (!font)
		return NULL;
	free(font->unicode);
	*font = (struct cmap){.scope = t->fonts.p, .used = t->tokens};
	memcpy(font->name, name.p, (size_t)(name.end - name.p));
	struct span dict = dictionary(t->doc, t->fonts, font->name);
	if (!dict.p)
		return NULL;
	font->wide = equal(value(dict, "/Encoding"), "/Identity-H");
	struct span ref = after(dict, "/ToUnicode");
	if (!ref.p)
		return font;
	int id = reference(&ref);
	const struct object *o = id > 0 ? lookup(t->doc, (unsigned)id) : NULL;
	if (!o)
		return font;
	unsigned char *owned = NULL;
	struct span b = decode(o, &owned);
	if (b.p) {
		font->unicode = calloc(MAP_SIZE, sizeof(uint16_t));
		if (font->unicode)
			mapping(font, b);
	}
	free(owned);
	return font;
}

static void string_text(struct text *t, struct span s) {
	bool hex = *s.p++ == '<';
	s.end--;
	struct span probe = s;
	bool wide = byte(&probe, hex) == 254 && byte(&probe, hex) == 255;
	if (wide)
		s = probe;
	while (s.p < s.end) {
		bool line_end = !hex && *s.p == '\r'; /* as it is in the file, not "\r" or "\015" */
		int c = byte(&s, hex);
		if (c == -2)
			continue;
		if (c < 0)
			break;
		if (wide || (t->font && t->font->wide)) {
			int lo = byte(&s, hex);
			if (lo < 0)
				break;
			c = c * 256 + lo;
		}
		if (!wide && t->font && t->font->unicode && c < MAP_SIZE && t->font->unicode[c])
			c = t->font->unicode[c];
		else if (!wide && !(t->font && t->font->wide) && !line_end &&
		         ((c >= 11 && c <= 15) || (c >= 27 && c <= 31)))
			c = 0xFB00 + (c - 11) % 16; /* TeX's fonts, whose own encoding no table repeats */
		if (c >= 0xd800 && c <= 0xdfff)
			c = '?';
		if (c >= 32 || c == '\n')
			put(t, (unsigned)c);
	}
}
/* Text can be drawn one glyph at a time, even across BT/ET pairs. Track
 * the baseline in hundredths, ignoring small rounding differences. */
static int coordinate(struct span s) {
	if (!s.p)
		return 0;
	int sign = 1, v = 0, scale = 100;
	if (*s.p == '-') {
		sign = -1;
		s.p++;
	}
	while (s.p < s.end && isdigit(*s.p) && v < 1000000)
		v = v * 10 + *s.p++ - '0';
	v *= 100;
	if (s.p < s.end && *s.p == '.') {
		s.p++;
		while (s.p < s.end && isdigit(*s.p) && scale > 1) {
			scale /= 10;
			v += (*s.p++ - '0') * scale;
		}
	}
	return sign * v;
}
static void newline(struct text *t) {
	while (t->n && t->buf[t->n - 1] == ' ')
		t->n--;
	if (t->n && t->buf[t->n - 1] != '\n')
		put(t, '\n');
}

static float real_number(struct span s) {
	if (!s.p)
		return 0;
	bool neg = *s.p == '-';
	if (neg || *s.p == '+')
		s.p++;
	float v = 0, step = 1;
	bool fraction = false;
	while (s.p < s.end) {
		unsigned c = *s.p++;
		if (c == '.')
			fraction = true;
		else if (c < '0' || c > '9')
			break;
		else if (fraction) {
			step *= 0.1f;
			v += (c - '0') * step;
		} else if (v < 1000000)
			v = v * 10 + (c - '0');
	}
	return neg ? -v : v;
}

static struct span inherited(const struct pdf *doc, const struct object *o, const char *key) {
	for (int depth = 0; o && depth < 24; depth++) {
		struct span s = after(o->dict, key), ref = s;
		if (s.p) {
			int id = reference(&ref);
			const struct object *v = id > 0 ? lookup(doc, (unsigned)id) : NULL;
			return v ? v->dict : s;
		}
		s = after(o->dict, "/Parent");
		int id = s.p ? reference(&s) : -1;
		o = id > 0 ? lookup(doc, (unsigned)id) : NULL;
	}
	return (struct span){0};
}

static struct drawing *page_drawing(
        const struct pdf *doc, const struct object *o, const struct fw89_picture_options *box) {
	struct span s = inherited(doc, o, "/CropBox");
	if (!s.p)
		s = inherited(doc, o, "/MediaBox");
	if (!s.p || !equal(token(&s), "[") || !box->max_width || !box->max_height || box->max_width > 1024 ||
	        box->max_height > 1024)
		return NULL;
	float x = real_number(token(&s)), y = real_number(token(&s));
	float w = real_number(token(&s)) - x, h = real_number(token(&s)) - y;
	if (w <= 0 || h <= 0)
		return NULL;
	s = inherited(doc, o, "/Rotate");
	int turn = s.p ? ((int)real_number(token(&s)) / 90 % 4 + 4) % 4 : 0;
	struct matrix m = {1, 0, 0, -1, -x, h + y};
	if (turn == 1)
		m = (struct matrix){0, 1, 1, 0, -y, -x};
	if (turn == 2)
		m = (struct matrix){-1, 0, 0, 1, w + x, -y};
	if (turn == 3)
		m = (struct matrix){0, -1, -1, 0, h + y, w + x};
	float width = turn % 2 ? h : w, height = turn % 2 ? w : h;
	float sx = box->max_width / width, sy = box->max_height / height, k = sx < sy ? sx : sy;
	if (!(k > 0 && k < 10000))
		return NULL;
	int pw = (int)(width * k + 0.5f), ph = (int)(height * k + 0.5f);
	if (!pw || !ph)
		return NULL;
	struct drawing *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->page = malloc(sizeof(*d->page) + pw * ph * 2);
	if (!d->page) {
		free(d);
		return NULL;
	}
	d->page->w = pw;
	d->page->h = ph;
	memset(d->page->px, 255, pw * ph * 2);
	d->g.ctm = compose((struct matrix){k, 0, 0, k, 0, 0}, m);
	d->g.scale = 1;
	d->g.size = 12;
	d->budget = 4000000;
	return d;
}

static void image_object(struct text *t, const struct object *o) {
	struct drawing *d = t->draw;
	if (!d || !d->budget)
		return;
	int w = number(value(o->dict, "/Width")), h = number(value(o->dict, "/Height"));
	int bits = number(value(o->dict, "/BitsPerComponent"));
	struct span cs = value(o->dict, "/ColorSpace");
	bool stencil = equal(value(o->dict, "/ImageMask"), "true");
	if (stencil)
		bits = 1;
	int colors = stencil ? 1 : equal(cs, "/DeviceRGB") ? 3 : equal(cs, "/DeviceGray") ? 1 : 0;
	bool raw = w > 0 && h > 0 && w <= 16384 && h <= 16384 && colors &&
	           (bits == 8 || (colors == 1 && (bits == 1 || bits == 2 || bits == 4)));
	if (!raw && !after(o->dict, "/DCTDecode").p)
		return;
	size_t need = raw ? (size_t)((w * bits * colors + 7) / 8) * h : 0;
	/* Leave room for PNG row filters and scanners that encode trailing
	   rows beyond /Height. Only sample the declared rectangle. */
	size_t limit = STREAM_LIMIT, ceiling = (bits == 1 ? 8u : 2u) * 1024 * 1024;
	if (raw && need <= ceiling && need + h > limit) {
		limit = need + h + 65536;
		if (limit > ceiling)
			limit = ceiling;
	}
	unsigned char *owned = NULL;
	bool jpeg = false;
	struct span data = decode_stream(o, &owned, limit, &jpeg);
	if (data.p && jpeg) {
		struct fw89_picture *pic = NULL;
		if (!fw89_picture_open_from_memory(data.p, (size_t)(data.end - data.p), t->box, &pic)) {
			draw_image(d, pic->pixels, pic->width, pic->height, RGB565, 16, false);
			fw89_picture_close(pic);
		}
	} else if (data.p && raw && (size_t)(data.end - data.p) >= need) {
		struct span range = after(o->dict, "/Decode");
		bool invert = colors == 1 && range.p && equal(token(&range), "[") &&
		              real_number(token(&range)) == 1;
		draw_image(d, data.p, w, h, stencil ? STENCIL : colors == 1 ? GRAY : RGB, bits, invert);
	}
	free(owned);
}

static void content(struct text *t, struct span s, struct span res, unsigned depth);
static void xobject(struct text *t, struct span res, struct span name, unsigned depth) {
	if (!name.p || *name.p != '/' || depth >= 6 || !t->objects || !res.p)
		return;
	struct span dict = dictionary(t->doc, res, "/XObject");
	if (!dict.p || !equal(token(&dict), "<<"))
		return;
	struct span key;
	while ((key = token(&dict)).p && !equal(key, ">>")) {
		int id = reference(&dict);
		if (id < 1)
			return;
		if (key.end - key.p != name.end - name.p || memcmp(key.p, name.p, key.end - key.p))
			continue;
		const struct object *o = lookup(t->doc, (unsigned)id);
		if (!o || !o->stream.p)
			return;
		t->objects--;
		struct span type = value(o->dict, "/Subtype");
		if (equal(type, "/Image"))
			image_object(t, o);
		if (!equal(type, "/Form"))
			return;
		unsigned char *owned = NULL;
		struct span b = decode(o, &owned);
		if (b.p) {
			struct span local = dictionary(t->doc, o->dict, "/Resources");
			if (!local.p)
				local = res;
			struct span fonts = t->fonts;
			struct cmap *font = t->font;
			struct place at = t->at;
			if (font)
				font->held++;
			t->at = (struct place){0};
			t->fonts = dictionary(t->doc, local, "/Font");
			struct drawing *d = t->draw;
			struct graphics saved;
			unsigned base = 0, overflow = 0;
			if (d) {
				saved = d->g;
				base = d->depth;
				overflow = d->overflow;
				struct span a = after(o->dict, "/Matrix");
				if (a.p && equal(token(&a), "[")) {
					float v[6];
					for (int i = 0; i < 6; i++)
						v[i] = real_number(token(&a));
					draw_op(d, "cm", v, 6);
				}
			}
			content(t, b, local, depth + 1);
			if (d) {
				d->g = saved;
				d->depth = base;
				d->overflow = overflow;
				d->count = 0;
			}
			newline(t);
			if (font)
				font->held--;
			t->at = at;
			t->fonts = fonts;
			t->font = font;
		}
		free(owned);
		return;
	}
}

static void content(struct text *t, struct span s, struct span res, unsigned depth) {
	float operands[6] = {0};
	int n = 0;
	unsigned floor = t->draw ? t->draw->depth : 0;

	struct place *at = &t->at;
	struct span tok, arg = {0}, prev = {0}, array = {0};
	while ((tok = token(&s)).p) {
		if (!(t->tokens++ & 255) && t->box->progress && !t->box->progress(0, t->box->context))
			return;
		if (*tok.p == '/') {
			prev = arg;
			arg = tok;
			continue;
		}
		if (equal(tok, "Do"))
			xobject(t, res, arg, depth);
		if (t->draw && !array.p) {
			if (isdigit(*tok.p) || *tok.p == '-' || *tok.p == '+' || *tok.p == '.') {
				if (n < 6)
					operands[n++] = real_number(tok);
			} else if (*tok.p != '(' && *tok.p != '<') {
				char op[4] = {0};
				if (tok.end - tok.p <= 3 &&
				        !(depth && equal(tok, "Q") && t->draw->depth <= floor)) {
					memcpy(op, tok.p, tok.end - tok.p);
					draw_op(t->draw, op, operands, n);
				}
				n = 0;
			}
		}

		if (equal(tok, "BT")) {
			at->in = true;
			at->positioned = false;
		}
		if (equal(tok, "Tf"))
			t->font = select_font(t, prev);
		else if (!at->in) {
			prev = arg;
			arg = tok;
			continue;
		} else if (equal(tok, "["))
			array = s;
		else if (equal(tok, "TJ") && array.p) {
			array.end = tok.p;
			struct span item;
			while ((item = token(&array)).p) {
				if (*item.p == '(' || *item.p == '<')
					string_text(t, item);
				else {
					if (t->draw) {
						float adjustment = real_number(item);
						draw_op(t->draw, "TJ", &adjustment, 1);
					}
					if (*item.p != '-')
						continue;
					item.p++;
					const unsigned char *dot = memchr(item.p, '.', (size_t)(item.end - item.p));
					if (dot)
						item.end = dot;
					if (number(item) > 120 && t->n < TEXT_LIMIT - 4)
						t->buf[t->n++] = ' ';
				}
			}
			array.p = NULL;
		} else {
			bool quote = equal(tok, "'") || equal(tok, "\"");
			if (quote || equal(tok, "T*")) {
				newline(t);
				at->baseline = false;
			} else if (equal(tok, "Tm") || equal(tok, "Td") || equal(tok, "TD")) {
				int x = coordinate(prev), y = coordinate(arg);
				if (equal(tok, "Tm") || !at->positioned) {
					if (!at->baseline || abs(y - at->last_y) > 25 || x < at->last_x - 25)
						newline(t);
					at->last_y = y;
					at->last_x = x;
					at->baseline = true;
				} else if (y != 0) {
					newline(t);
					at->baseline = false;
				}
				at->positioned = true;
			}
			if ((quote || equal(tok, "Tj")) && arg.p && (*arg.p == '(' || *arg.p == '<'))
				string_text(t, arg);
		}
		if (equal(tok, "ET")) {
			if (!at->positioned)
				newline(t);
			at->in = false;
		}
		prev = arg;
		arg = tok;
	}
}
char *pdf_read_page(const struct pdf *d, unsigned page, const struct fw89_picture_options *box,
        struct bitmap **out) {
	*out = NULL;
	if (page >= pdf_pages(d))
		return NULL;
	const struct object *o = lookup(d, d->page[page]);
	struct span s = after(o->dict, "/Contents");
	if (!s.p)
		return NULL;
	/* The array of a page's streams can be an object of its own. */
	struct span ref = s;
	int list = reference(&ref);
	const struct object *l = list > 0 ? lookup(d, (unsigned)list) : NULL;
	if (l && !l->stream.p)
		s = l->dict;
	skip(&s);
	bool array = s.p < s.end && *s.p == '[';
	if (array)
		s.p++;
	struct text t = {.doc = d, .buf = malloc(TEXT_LIMIT), .box = box, .objects = 128};
	struct span res = resources(d, o);
	if (res.p)
		t.fonts = dictionary(d, res, "/Font");
	if (!t.buf)
		return NULL;
	t.draw = page_drawing(d, o, box);
	for (unsigned i = 0; i < 64; i++) {
		if (box->progress && !box->progress(0, box->context))
			break;
		int id = reference(&s);
		if (id < 1)
			break;
		o = lookup(d, (unsigned)id);
		if (!o || !o->stream.p)
			break;
		unsigned char *owned = NULL;
		struct span b = decode(o, &owned);
		if (b.p)
			content(&t, b, res, 0);
		free(owned);
		if (!t.at.in) {
			newline(&t);
			t.at.baseline = false;
		}
		if (!array)
			break;
	}
	newline(&t);
	for (unsigned i = 0; i < FONTS; i++)
		free(t.cache[i].unicode);
	if (t.draw) {
		struct bitmap *page_image = t.draw->page;
		for (int i = 0; i < page_image->w * page_image->h; i++)
			if (page_image->px[i] != 0xffff) {
				*out = page_image;
				break;
			}
		if (!*out)
			free(page_image);
		free(t.draw);
	}
	if (!t.n) {
		free(t.buf);
		return NULL;
	}
	t.buf[t.n] = 0;
	return t.buf;
}

/* A common scan is a single DCT image filling the page. */
const void *pdf_scan(const struct pdf *d, unsigned page, size_t *length) {
	if (page >= pdf_pages(d))
		return NULL;
	const struct object *o = lookup(d, d->page[page]);
	struct span res = resources(d, o);
	if (!res.p)
		return NULL;
	struct span s = dictionary(d, res, "/XObject");
	if (!s.p || !equal(token(&s), "<<"))
		return NULL;
	struct span image = token(&s);
	if (!image.p || *image.p != '/')
		return NULL;
	int id = reference(&s);
	if (id <= 0 || !equal(token(&s), ">>"))
		return NULL;
	o = lookup(d, (unsigned)id);
	if (!o || !o->stream.p || !equal(value(o->dict, "/Subtype"), "/Image") ||
	        !filter_is(o, "/DCTDecode"))
		return NULL;
	*length = (size_t)(o->stream.end - o->stream.p);
	return o->stream.p;
}
