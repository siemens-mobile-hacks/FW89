/* SPDX-License-Identifier: MIT */
/*
 * HTML to plain text (html.h). One pass over the document with a small state: pending line
 * breaks (1 for a line, 2 for a paragraph) and a pending space are written before the next
 * character, so whitespace collapses and tags never leave gaps of their own. The output never
 * exceeds the input plus the link list, so the buffer is allocated once.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "html.h"

#define LINK_LIST_MAX (HTML_LINKS_MAX * (URL_MAX + 8) + 32)
#define SKIP_NAME_MAX 8

struct out {
	char *buf;
	size_t cap, len;
	unsigned nl; /* line breaks pending before the next character */
	bool sp;     /* a space pending */
	bool bullet; /* "• " pending: inside a list item */
	int link;    /* the open link's number, 0 for none */
	char skip_name[SKIP_NAME_MAX]; /* the element whose content is skipped */
	size_t skip_name_n;
};

static void put(struct out *o, char c) {
	if (o->len + 1 < o->cap)
		o->buf[o->len++] = c;
}

static void puts_(struct out *o, const char *s) {
	while (*s)
		put(o, *s++);
}

static bool is_space(char c) {
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool is_alpha(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_name_char(char c) {
	return is_alpha(c) || (c >= '0' && c <= '9');
}

/* Writes what is pending before the next character. */
static void pending(struct out *o) {
	if (!o->len) {
		o->nl = 0;
		o->sp = false;
	} else if (o->nl) {
		for (unsigned i = 0; i < o->nl; i++)
			put(o, '\n');
		o->nl = 0;
		o->sp = false;
	} else if (o->sp) {
		put(o, ' ');
		o->sp = false;
	}
	if (o->bullet) {
		puts_(o, "\xE2\x80\xA2 ");
		o->bullet = false;
	}
}

static void text(struct out *o, char c) {
	if (is_space(c)) {
		o->sp = true;
		return;
	}
	if ((unsigned char)c < 0x20 || (unsigned char)c == 0x7f)
		return;
	pending(o);
	put(o, c);
}

static void breaks(struct out *o, unsigned n) {
	if (n > o->nl)
		o->nl = n;
	o->bullet = false;
}

static void space(struct out *o) {
	o->sp = o->len > 0;
}

/* " [n]" after a link's text. */
static void link_marker(struct out *o, int n) {
	char m[16];

	if (n <= 0)
		return;
	space(o);
	pending(o);
	snprintf(m, sizeof(m), "[%d]", n);
	puts_(o, m);
	o->sp = false;
}

static const char *find(const char *hay, size_t n, const char *needle) {
	size_t m = strlen(needle);

	if (!m || m > n)
		return NULL;
	for (size_t i = 0; i + m <= n; i++)
		if (!memcmp(hay + i, needle, m))
			return hay + i;
	return NULL;
}

static bool iequal(const char *a, size_t n, const char *b) {
	return strlen(b) == n && !strncasecmp(a, b, n);
}

/* --- entities ------------------------------------------------------------------------------- */

static const struct {
	const char *name;
	uint32_t code;
} entities[] = {
        {"amp", '&'},      {"lt", '<'},        {"gt", '>'},        {"quot", '"'},
        {"apos", '\''},    {"nbsp", 0xa0},     {"copy", 0xa9},     {"reg", 0xae},
        {"trade", 0x2122}, {"hellip", 0x2026}, {"mdash", 0x2014},  {"ndash", 0x2013},
        {"laquo", 0xab},   {"raquo", 0xbb},    {"deg", 0xb0},      {"plusmn", 0xb1},
        {"times", 0xd7},   {"divide", 0xf7},   {"middot", 0xb7},   {"bull", 0x2022},
        {"euro", 0x20ac},  {"pound", 0xa3},    {"yen", 0xa5},      {"cent", 0xa2},
        {"sect", 0xa7},    {"para", 0xb6},     {"szlig", 0xdf},    {"agrave", 0xe0},
        {"aacute", 0xe1},  {"acirc", 0xe2},    {"atilde", 0xe3},   {"auml", 0xe4},
        {"aring", 0xe5},   {"ccedil", 0xe7},   {"egrave", 0xe8},   {"eacute", 0xe9},
        {"ecirc", 0xea},   {"euml", 0xeb},     {"igrave", 0xec},   {"iacute", 0xed},
        {"ntilde", 0xf1},  {"ograve", 0xf2},   {"oacute", 0xf3},   {"ocirc", 0xf4},
        {"ouml", 0xf6},    {"ugrave", 0xf9},   {"uacute", 0xfa},   {"ucirc", 0xfb},
        {"uuml", 0xfc},    {"yuml", 0xff},     {"oslash", 0xf8},   {"aelig", 0xe6},
        {"Agrave", 0xc0},  {"Aacute", 0xc1},   {"Acirc", 0xc2},    {"Atilde", 0xc3},
        {"Auml", 0xc4},    {"Aring", 0xc5},    {"Ccedil", 0xc7},   {"Egrave", 0xc8},
        {"Eacute", 0xc9},  {"Ecirc", 0xca},    {"Euml", 0xcb},     {"Igrave", 0xcc},
        {"Iacute", 0xcd},  {"Ntilde", 0xd1},   {"Ograve", 0xd2},   {"Oacute", 0xd3},
        {"Ocirc", 0xd4},   {"Ouml", 0xd6},     {"Ugrave", 0xd9},   {"Uacute", 0xda},
        {"Ucirc", 0xdb},   {"Uuml", 0xdc},     {"Yuml", 0x178},    {"Oslash", 0xd8},
        {"AElig", 0xc6},   {"alpha", 0x3b1},   {"beta", 0x3b2},    {"mu", 0x3bc},
        {"pi", 0x3c0},     {"larr", 0x2190},   {"rarr", 0x2192},   {"uarr", 0x2191},
        {"darr", 0x2193},  {"minus", 0x2212},  {"infin", 0x221e},  {"ne", 0x2260},
};

static void utf8(struct out *o, uint32_t c) {
	char b[4];
	size_t n;

	if (c < 0x80) {
		text(o, (char)c);
		return;
	}
	if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
		return;
	n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
	b[0] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | (c >> (6 * (n - 1))));
	for (size_t i = 1; i < n; i++)
		b[i] = (char)(0x80 | ((c >> (6 * (n - 1 - i))) & 0x3f));
	pending(o);
	for (size_t i = 0; i < n; i++)
		put(o, b[i]);
}

/* At '&': the entity's character(s) if it is one we know, else the ampersand as text. Returns
   how many bytes were used. */
static size_t entity(struct out *o, const char *p, size_t left) {
	const char *semi;
	size_t n;

	if (left < 3)
		goto literal;
	semi = find(p + 1, left - 1 > 10 ? 10 : left - 1, ";");
	if (!semi)
		goto literal;
	n = (size_t)(semi - p - 1);
	if (n >= 2 && p[1] == '#') {
		uint32_t v = 0;

		if (p[2] == 'x' || p[2] == 'X') {
			for (size_t i = 3; i < n + 1; i++) {
				char c = p[i];

				if (c >= '0' && c <= '9')
					v = v * 16 + (uint32_t)(c - '0');
				else if (c >= 'a' && c <= 'f')
					v = v * 16 + (uint32_t)(c - 'a' + 10);
				else if (c >= 'A' && c <= 'F')
					v = v * 16 + (uint32_t)(c - 'A' + 10);
				else
					goto literal;
				if (v > 0x10ffff)
					goto literal;
			}
		} else {
			for (size_t i = 2; i < n + 1; i++) {
				if (p[i] < '0' || p[i] > '9')
					goto literal;
				v = v * 10 + (uint32_t)(p[i] - '0');
				if (v > 0x10ffff)
					goto literal;
			}
		}
		if (v)
			utf8(o, v);
		return n + 2;
	}
	/* Prefer the exact character (&Eacute; versus &eacute;) while still accepting &AMP;. */
	uint32_t code = 0;
	for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
		if (strlen(entities[i].name) != n || strncasecmp(p + 1, entities[i].name, n))
			continue;
		code = entities[i].code;
		if (!memcmp(p + 1, entities[i].name, n))
			break;
	}
	if (code) {
		utf8(o, code);
		return n + 2;
	}
literal:
	text(o, '&');
	return 1;
}

/* --- tags ----------------------------------------------------------------------------------- */

enum tag_class {
	TC_INLINE,
	TC_LINE,      /* a line break before and after */
	TC_PARAGRAPH, /* a blank line before and after */
	TC_CELL,      /* a space */
	TC_ITEM,      /* a line break, then a bullet */
	TC_SKIP,      /* script, style, svg: nothing until the end tag */
	TC_TITLE,
	TC_LINK,
	TC_IMAGE,
};

static const struct {
	const char *name;
	uint8_t cls;
} tags[] = {
        {"p", TC_PARAGRAPH},        {"h1", TC_PARAGRAPH},    {"h2", TC_PARAGRAPH},
        {"h3", TC_PARAGRAPH},       {"h4", TC_PARAGRAPH},    {"h5", TC_PARAGRAPH},
        {"h6", TC_PARAGRAPH},       {"ul", TC_PARAGRAPH},    {"ol", TC_PARAGRAPH},
        {"dl", TC_PARAGRAPH},       {"table", TC_PARAGRAPH}, {"blockquote", TC_PARAGRAPH},
        {"pre", TC_PARAGRAPH},      {"form", TC_PARAGRAPH},  {"hr", TC_PARAGRAPH},
        {"address", TC_PARAGRAPH},  {"figure", TC_PARAGRAPH}, {"section", TC_PARAGRAPH},
        {"article", TC_PARAGRAPH},  {"aside", TC_PARAGRAPH}, {"header", TC_PARAGRAPH},
        {"footer", TC_PARAGRAPH},   {"nav", TC_PARAGRAPH},   {"main", TC_PARAGRAPH},
        {"fieldset", TC_PARAGRAPH}, {"hgroup", TC_PARAGRAPH}, {"center", TC_PARAGRAPH},
        {"div", TC_LINE},           {"br", TC_LINE},         {"tr", TC_LINE},
        {"dt", TC_LINE},            {"dd", TC_LINE},         {"tbody", TC_LINE},
        {"thead", TC_LINE},         {"tfoot", TC_LINE},      {"figcaption", TC_LINE},
        {"legend", TC_LINE},        {"details", TC_LINE},    {"summary", TC_LINE},
        {"caption", TC_LINE},       {"li", TC_ITEM},         {"td", TC_CELL},
        {"th", TC_CELL},            {"script", TC_SKIP},     {"style", TC_SKIP},
        {"svg", TC_SKIP},           {"title", TC_TITLE},     {"a", TC_LINK},
        {"img", TC_IMAGE},
};

static enum tag_class tag_class(const char *name, size_t n) {
	for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
		if (strlen(tags[i].name) == n && !strncasecmp(name, tags[i].name, n))
			return (enum tag_class)tags[i].cls;
	return TC_INLINE;
}

static void add_link(struct html_links *links, const struct url *base, const char *href,
        size_t n, struct out *o) {
	char ref[URL_MAX + 2];
	struct url u;

	if (!links || links->count >= HTML_LINKS_MAX || !n || n > URL_MAX)
		return;
	/* Decode the attribute exactly once, including &amp; between query parameters. */
	struct out attr = {.buf = ref, .cap = sizeof(ref)};
	for (size_t i = 0; i < n;) {
		if (href[i] == '&')
			i += entity(&attr, href + i, n - i);
		else
			put(&attr, href[i++]);
	}
	ref[attr.len] = 0;
	if (url_join(&u, base, ref) < 0)
		return;
	/* Allow one extra byte here to detect a full URL too long for the link list. */
	url_text(&u, ref, sizeof(ref));
	if (strlen(ref) > URL_MAX)
		return;
	strcpy(links->link[links->count].url, ref);
	o->link = (int)++links->count;
}

struct attr {
	const char *name;
	size_t name_len;
	const char *value;
	size_t value_len;
};

/* The attribute at i (its name); returns the index after it. */
static size_t attribute(const char *p, size_t len, size_t i, struct attr *a) {
	a->name = p + i;
	a->name_len = 0;
	a->value = NULL;
	a->value_len = 0;
	while (i < len && !is_space(p[i]) && !strchr("=>/", p[i]))
		i++;
	a->name_len = (size_t)(p + i - a->name);
	size_t eq = i;
	while (eq < len && is_space(p[eq]))
		eq++;
	if (eq < len && p[eq] == '=') {
		i = eq + 1;
		while (i < len && is_space(p[i]))
			i++;
		if (i < len && (p[i] == '"' || p[i] == '\'')) {
			char q = p[i++];

			a->value = p + i;
			while (i < len && p[i] != q)
				i++;
			a->value_len = (size_t)(p + i - a->value);
			if (i < len)
				i++;
		} else {
			a->value = p + i;
			while (i < len && !is_space(p[i]) && p[i] != '>')
				i++;
			a->value_len = (size_t)(p + i - a->value);
		}
	}
	return i;
}

/* The tag at p[i] (after '<'): its effect on the text. Returns the index just past '>', or len
   at the end of the document. */
static size_t tag(struct out *o, const char *p, size_t len, size_t i, const struct url *base,
        struct html_links *links, bool *skipping) {
	bool closing = p[i] == '/', self_closing = false;
	size_t start, name_n;
	struct attr href = {NULL, 0, NULL, 0}, alt = {NULL, 0, NULL, 0};
	enum tag_class cls;

	if (closing)
		i++;
	if (i >= len)
		return len;
	if (!is_alpha(p[i])) {
		const char *end;

		if (p[i] == '!') {
			if (len - i >= 4 && !memcmp(p + i, "!--", 3)) {
				end = find(p + i + 3, len - i - 3, "-->");
				return end ? (size_t)(end - p) + 3 : len;
			}
			end = memchr(p + i, '>', len - i);
			return end ? (size_t)(end - p) + 1 : len;
		}
		if (p[i] == '?') {
			end = find(p + i, len - i, "?>");
			return end ? (size_t)(end - p) + 2 : len;
		}
		/* A "<" in text. */
		text(o, '<');
		return i;
	}
	start = i;
	while (i < len && is_name_char(p[i]))
		i++;
	name_n = i - start;
	while (i < len && p[i] != '>') {
		struct attr a;
		size_t next;

		if (is_space(p[i])) {
			i++;
			continue;
		}
		if (p[i] == '/') {
			self_closing = true;
			i++;
			continue;
		}
		next = attribute(p, len, i, &a);
		if (next == i) {
			i++;
			continue;
		}
		i = next;
		if (!a.value)
			continue;
		/* The first of two counts. */
		if (!href.value && iequal(a.name, a.name_len, "href"))
			href = a;
		else if (!alt.value && iequal(a.name, a.name_len, "alt"))
			alt = a;
	}
	if (i < len)
		i++;

	cls = tag_class(p + start, name_n);
	switch (cls) {
		case TC_PARAGRAPH:
			breaks(o, 2);
			break;
		case TC_LINE:
			breaks(o, 1);
			break;
		case TC_ITEM:
			breaks(o, 1);
			o->bullet = !closing && !self_closing;
			break;
		case TC_CELL:
			space(o);
			break;
		case TC_TITLE:
			if (closing)
				breaks(o, 2);
			break;
		case TC_LINK:
			if (!closing && !self_closing)
				add_link(links, base, href.value, href.value_len, o);
			else {
				link_marker(o, o->link);
				o->link = 0;
			}
			break;
		case TC_IMAGE:
			if (alt.value && alt.value_len && !closing) {
				space(o);
				pending(o);
				put(o, '[');
				for (size_t k = 0; k < alt.value_len; k++)
					text(o, alt.value[k]);
				pending(o);
				put(o, ']');
				o->sp = true;
			}
			break;
		case TC_SKIP:
			if (!closing && !self_closing && name_n < SKIP_NAME_MAX) {
				*skipping = true;
				o->skip_name_n = name_n;
				memcpy(o->skip_name, p + start, name_n);
				o->skip_name[name_n] = '\0';
			}
			break;
		case TC_INLINE:
			break;
	}
	return i;
}

char *html_to_text(const char *html, size_t len, const struct url *base, struct html_links *links,
        const char *links_title, const char *tail) {
	struct out o = {.nl = 0};
	size_t cap = len + LINK_LIST_MAX + (tail ? strlen(tail) + 2 : 0) + 16;
	size_t i = 0;
	bool skipping = false;

	o.buf = malloc(cap);
	if (!o.buf)
		return NULL;
	o.cap = cap;
	if (links)
		links->count = 0;

	while (i < len) {
		char c = html[i];

		if (skipping) {
			/* Inside script, style or svg: only the end tag matters. */
			if (c == '<' && i + 2 + o.skip_name_n <= len && html[i + 1] == '/' &&
			    !strncasecmp(html + i + 2, o.skip_name, o.skip_name_n)) {
				skipping = false;
				while (i < len && html[i] != '>')
					i++;
				if (i < len)
					i++;
			} else
				i++;
			continue;
		}
		if (c == '<') {
			i = tag(&o, html, len, i + 1, base, links, &skipping);
			continue;
		}
		if (c == '&') {
			i += entity(&o, html + i, len - i);
			continue;
		}
		text(&o, c);
		i++;
	}
	/* Trailing whitespace was never written; pending breaks are dropped here. */
	if (links && links->count && links_title) {
		if (o.len) {
			put(&o, '\n');
			put(&o, '\n');
		}
		puts_(&o, links_title);
		for (unsigned n = 0; n < links->count; n++) {
			char m[16];

			put(&o, '\n');
			snprintf(m, sizeof(m), "[%u] ", n + 1);
			puts_(&o, m);
			puts_(&o, links->link[n].url);
		}
	}
	if (tail) {
		if (o.len) {
			put(&o, '\n');
			put(&o, '\n');
		}
		puts_(&o, tail);
	}
	o.buf[o.len] = '\0';
	return o.buf;
}
