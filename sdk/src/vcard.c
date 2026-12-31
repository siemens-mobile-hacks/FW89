/* SPDX-License-Identifier: MIT */
/* vCard 2.1, 3.0 and 4.0, as far as a contact here holds them. Adapted from 7cmOS sdk/src/vcard.c,
 * which reads a whole card into memory; here a line at a time is enough, as photos are skipped. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <text/text.h>

#include <fw89/settings.h>

#include "vcard.h"

uint32_t vcard_crc32(uint32_t crc, const void *data, size_t len) {
	static const uint32_t nibble[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190,
	        0x6B6B51F4, 0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
	        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
	const uint8_t *p = data;
	crc = ~crc;
	while (len--) {
		crc ^= *p++;
		crc = crc >> 4 ^ nibble[crc & 15];
		crc = crc >> 4 ^ nibble[crc & 15];
	}
	return ~crc;
}

/* --- Lines -------------------------------------------------------------------------------- */

void vcard_reader_init(struct vcard_reader *r, int fd, uint32_t pos, uint8_t *buf, uint32_t size) {
	memset(r, 0, sizeof(*r));
	r->fd = fd;
	r->pos = pos;
	r->buf = buf;
	r->size = size;
}

/* 1 with bytes in buf, 0 at the end or after an error (r->err), or -EAGAIN. */
static int fill(struct vcard_reader *r) {
	if (r->at < r->have)
		return 1;
	if (r->err)
		return 0;
	if (r->step && r->filled)
		return -EAGAIN;
	ssize_t n;
	do
		n = read(r->fd, r->buf, r->size);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		r->err = -errno;
	r->filled = true;
	r->at = 0;
	r->have = n > 0 ? (uint32_t)n : 0;
	return n > 0;
}

static void skip(struct vcard_reader *r, size_t n) {
	if (!r->step)
		r->crc = vcard_crc32(r->crc, r->buf + r->at, n);
	r->at += (uint32_t)n;
	r->pos += (uint32_t)n;
}

static void add(struct vcard_reader *r, const uint8_t *s, size_t n) {
	size_t room = sizeof(r->line) - 1 - r->len;
	r->last = s[n - 1];
	if (n > room) {
		r->cut_line = true;
		n = room;
	}
	for (size_t i = 0; i < n; i++)
		r->line[r->len++] = s[i] ? (char)s[i] : ' ';
}

static bool quoted_printable(const char *line, size_t len) {
	static const char want[] = "QUOTED-PRINTABLE";
	const char *colon = memchr(line, ':', len);
	for (const char *p = line; colon && p + sizeof(want) - 1 <= colon; p++)
		if (!strncasecmp(p, want, sizeof(want) - 1))
			return true;
	return false;
}

/* The next line with its continuations; what doesn't fit is dropped, so a picture costs only the
   search for its line ends. 1, 0 at the end, or -EAGAIN: the line goes on at the next call. */
static int read_line(struct vcard_reader *r) {
	int rc;
	if (!r->in_line) {
		r->in_line = true;
		r->line_end = r->cr = r->cut_line = false;
		r->last = 0;
		r->len = 0;
		r->line_pos = r->pos;
		r->line_crc = r->crc;
	}
	while ((rc = fill(r)) > 0) {
		const uint8_t *s = r->buf + r->at;
		if (r->line_end) {
			if (!r->last || (*s != ' ' && *s != '\t'))
				break;
			r->line_end = false;
			skip(r, 1);
			continue;
		}
		size_t have = r->have - r->at;
		const uint8_t *end = memchr(s, '\n', have);
		size_t n = end ? (size_t)(end - s) : have, text = n;
		if (n) {
			if (r->cr)
				add(r, (const uint8_t *)"\r", 1);
			/* Kept back until it is known whether a line feed follows. */
			r->cr = s[n - 1] == '\r';
			text -= r->cr;
			if (text)
				add(r, s, text);
		}
		skip(r, n + (end != NULL));
		if (!end)
			continue;
		r->cr = false;
		if (r->last == '=' && quoted_printable(r->line, r->len)) {
			if (!r->cut_line)
				r->len--;
			r->last = 0;
		} else {
			r->line_end = true;
		}
	}
	if (rc < 0)
		return rc;
	r->line[r->len] = 0;
	r->in_line = false;
	return r->pos != r->line_pos;
}

/* --- Values ------------------------------------------------------------------------------- */

struct property {
	char name[16];
	bool cell, home, work, base64, quoted;
	enum tx_enc charset; /* TX_UTF8 when none is given */
	bool unknown_charset;
	char *value;
};

static bool is(const char *s, size_t len, const char *want) {
	return strlen(want) == len && !strncasecmp(s, want, len);
}

static void type(struct property *p, const char *s, size_t len) {
	while (len) {
		if (*s == ',' || *s == '"') {
			s++;
			len--;
			continue;
		}
		size_t n = 0;
		while (n < len && s[n] != ',' && s[n] != '"')
			n++;
		p->cell |= is(s, n, "CELL");
		p->home |= is(s, n, "HOME");
		p->work |= is(s, n, "WORK");
		p->quoted |= is(s, n, "QUOTED-PRINTABLE");
		p->base64 |= is(s, n, "BASE64");
		s += n;
		len -= n;
	}
}

static void parameter(struct property *p, const char *s, size_t len) {
	const char *eq = memchr(s, '=', len);
	if (!eq) {
		type(p, s, len);
		return;
	}
	size_t key = (size_t)(eq - s);
	const char *v = eq + 1;
	size_t n = len - key - 1;
	if (is(s, key, "TYPE")) {
		type(p, v, n);
	} else if (is(s, key, "ENCODING")) {
		p->quoted |= is(v, n, "QUOTED-PRINTABLE");
		p->base64 |= is(v, n, "BASE64") || is(v, n, "B");
	} else if (is(s, key, "CHARSET")) {
		if (is(v, n, "WINDOWS-1251") || is(v, n, "CP1251"))
			p->charset = TX_CP1251;
		else if (is(v, n, "ISO-8859-1") || is(v, n, "WINDOWS-1252") || is(v, n, "US-ASCII"))
			p->charset = TX_LATIN1;
		else
			p->unknown_charset = !is(v, n, "UTF-8") && !is(v, n, "UTF8");
	}
}

/* "group.NAME;PARAM=x;TYPE:value" */
static bool split(char *line, struct property *p) {
	memset(p, 0, sizeof(*p));
	p->charset = TX_UTF8;
	bool quote = false;
	char *start = line;
	unsigned part = 0;
	for (char *s = line;; s++) {
		if (!*s)
			return false;
		if (*s == '"')
			quote = !quote;
		if (quote || (*s != ':' && *s != ';'))
			continue;
		size_t len = (size_t)(s - start);
		if (part++) {
			parameter(p, start, len);
		} else {
			for (size_t i = len; i > 0; i--)
				if (start[i - 1] == '.') {
					len -= i;
					start += i;
					break;
				}
			if (!len)
				return false;
			/* A long name is none of those looked for. */
			snprintf(p->name, sizeof(p->name), "%.*s", (int)len, start);
		}
		start = s + 1;
		if (*s == ':') {
			p->value = s + 1;
			return true;
		}
	}
}

static int hex(char c) {
	return c >= '0' && c <= '9'   ? c - '0'
	       : c >= 'A' && c <= 'F' ? c - 'A' + 10
	       : c >= 'a' && c <= 'f' ? c - 'a' + 10
	                              : -1;
}

static void unquote(char *s) {
	char *w = s;
	while (*s) {
		int a = s[0] == '=' ? hex(s[1]) : -1, b = a >= 0 ? hex(s[2]) : -1;
		if (b < 0) {
			*w++ = *s++;
			continue;
		}
		int c = a << 4 | b;
		if (c && c != '\r')
			*w++ = (char)c;
		s += 3;
	}
	*w = 0;
}

/* A line cut for its length can end inside a character. */
static void trim_partial(char *s) {
	size_t n = strlen(s), i = n;
	while (i > 0 && n - i < 4 && ((uint8_t)s[i - 1] & 0xC0) == 0x80)
		i--;
	if (i > 0 && (uint8_t)s[i - 1] >= 0xC0 && !tx_utf8_valid(s + i - 1, n - i + 1))
		s[i - 1] = 0;
}

/* The value as UTF-8, in place or in out. */
static const char *decode(struct property *p, bool cut, char *out, size_t cap) {
	if (p->quoted)
		unquote(p->value);
	if (cut && p->charset == TX_UTF8)
		trim_partial(p->value);
	size_t len = strlen(p->value);
	enum tx_enc enc = p->charset;
	if (enc == TX_UTF8) {
		if (tx_utf8_valid(p->value, len))
			return p->value;
		/* Phones of the time wrote their own code page without saying so. */
		int32_t cp1251 = 0;
		fw89_system_setting_get(FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING, &cp1251);
		enc = cp1251 ? TX_CP1251 : TX_LATIN1;
	}
	out[0] = 0;
	tx_append_utf8(enc, (const uint8_t *)p->value, len, out, cap);
	return out;
}

/* Copies up to the next unescaped ';' if list is set, else all; returns what follows. */
static const char *text(const char *s, char *out, size_t cap, bool list, bool lines) {
	size_t n = 0;
	bool full = false;
	while (*s && !(list && *s == ';')) {
		size_t len = 1;
		char c = *s;
		if (c == '\\' && s[1]) {
			c = *++s;
			if (c == 'n' || c == 'N')
				c = '\n';
		}
		if ((uint8_t)c >= 0x80)
			tx_utf8_decode((const uint8_t *)s, strlen(s), &len);
		if (((uint8_t)c < 0x20 && !(lines && c == '\n')) || c == 0x7F)
			c = ' ';
		if (!(n == 0 && (c == ' ' || c == '\n'))) {
			full |= n + len >= cap;
			if (!full) {
				memcpy(out + n, s, len);
				if (len == 1)
					out[n] = c;
				n += len;
			}
		}
		s += len;
	}
	while (n && (out[n - 1] == ' ' || out[n - 1] == '\n'))
		n--;
	out[n] = 0;
	return *s ? s + 1 : s;
}

/* A semicolon that is the wait of Android and iOS, and not a parameter's. */
static bool waits(const char *s) {
	return *s == ';' && s[1] && strchr("0123456789*#", s[1]);
}

/* The tones' part: p and w as they are, a comma and the Siemens phones' + as p, a wait as w.
   False if there is something else in it, or no room. */
static bool tones(const char *s, char out[FW89_PHONE_NUMBER_MAX + 1], size_t n) {
	for (; *s && (*s != ';' || waits(s)); s++) {
		if (strchr(" -.()/\t\\", *s))
			continue;
		if (!strncmp(s, "\xC2\xA0", 2)) {
			s++;
			continue;
		}
		char c = *s == ',' || *s == '+' || *s == 'P' ? 'p' : *s == 'W' || *s == ';' ? 'w' : *s;
		if (!strchr("0123456789*#pw", c) || n == FW89_PHONE_NUMBER_MAX)
			return false;
		out[n++] = c;
	}
	while (n && (out[n - 1] == 'p' || out[n - 1] == 'w'))
		n--;
	out[n] = 0;
	return true;
}

bool vcard_number(const char *s, char out[FW89_PHONE_NUMBER_MAX + 1], bool *cut) {
	size_t n = 0;
	bool digit = false;
	*cut = false;
	if (!strncasecmp(s, "tel:", 4))
		s += 4;
	for (; *s && *s != ';'; s++) {
		if (strchr(" -.()/\t\\", *s))
			continue;
		if (!strncmp(s, "\xC2\xA0", 2)) {
			s++;
			continue;
		}
		if (digit && strchr("pPwW,+", *s))
			break;
		if (!((*s >= '0' && *s <= '9') || *s == '*' || *s == '#' || (*s == '+' && !n)))
			return false;
		if (n == FW89_PHONE_NUMBER_MAX)
			return false;
		digit |= *s >= '0' && *s <= '9';
		out[n++] = *s;
	}
	/* RFC 3966's extension is dialled after the answer too. */
	char extension[FW89_PHONE_NUMBER_MAX + 2] = "p";
	if (!strncasecmp(s, ";ext=", 5)) {
		snprintf(extension + 1, sizeof(extension) - 1, "%s", s + 5);
		s = extension;
	}
	out[n] = 0;
	if (digit && *s && !tones(s, out, n)) {
		*cut = true;
		out[n] = 0;
	}
	return digit;
}

/* --- Cards -------------------------------------------------------------------------------- */

static void add_number(struct vcard_reader *r, const struct property *p, const char *value,
        struct fw89_contact *c) {
	char number[FW89_PHONE_NUMBER_MAX + 1];
	bool cut;
	if (!vcard_number(value, number, &cut)) {
		r->cut |= *value != 0;
		return;
	}
	r->cut |= cut;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++) {
		if (!strcmp(c->numbers[i].number, number))
			return;
		if (c->numbers[i].number[0])
			continue;
		strcpy(c->numbers[i].number, number);
		c->numbers[i].kind = p->cell   ? FW89_PHONE_NUMBER_MOBILE
		                     : p->work ? FW89_PHONE_NUMBER_WORK
		                     : p->home ? FW89_PHONE_NUMBER_HOME
		                               : FW89_PHONE_NUMBER_OTHER;
		return;
	}
	r->cut = true;
}

/* 1980-05-21 and 19800521, also with a time after them, and without a year --05-21, --0521. Apple
   writes the year 1604 for none. */
static void birthday(const char *v, struct fw89_birthday *b) {
	unsigned y = 0, m, d;
	int n;
	if (!strncmp(v, "--", 2))
		n = 1 + sscanf(v + 2, v[4] == '-' ? "%2u-%2u" : "%2u%2u", &m, &d);
	else
		n = sscanf(v, strlen(v) > 4 && v[4] == '-' ? "%4u-%2u-%2u" : "%4u%2u%2u", &y, &m, &d);
	struct fw89_birthday to = {
	        .year = (uint16_t)(y == 1604 ? 0 : y), .month = (uint8_t)m, .day = (uint8_t)d, .remind_at_minute = -1};
	if (n == 3 && m && vcard_birthday_ok(&to)) {
		b->year = to.year;
		b->month = to.month;
		b->day = to.day;
	}
}

bool vcard_birthday_ok(const struct fw89_birthday *b) {
	static const uint8_t days[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (!b->month)
		return true;
	bool leap = !b->year || (!(b->year % 4) && (b->year % 100 || !(b->year % 400)));
	return b->month <= 12 && b->day && b->day <= days[b->month - 1] &&
	       (b->month != 2 || b->day < 29 || leap) && (!b->year || (b->year >= 1800 && b->year <= 2200)) &&
	       b->remind_at_minute >= -1 && b->remind_at_minute < 24 * 60;
}

static void add_property(
        struct vcard_reader *r, struct property *p, struct fw89_contact *c, struct vcard_names *names) {
	static const char *const known[] = {"FN", "N", "ORG", "NICKNAME", "TEL", "EMAIL", "NOTE",
	        "BDAY", "X-FW89-REMIND"};
	unsigned k = 0;
	while (k < sizeof(known) / sizeof(known[0]) && strcasecmp(p->name, known[k]))
		k++;
	if (k == sizeof(known) / sizeof(known[0]) || p->base64 || p->unknown_charset)
		return;
	char utf8[1024];
	const char *v = decode(p, r->cut_line, utf8, sizeof(utf8));
	switch (k) {
		case 0:
			if (!c->name[0])
				text(v, c->name, sizeof(c->name), false, false);
			break;
		case 1: {
			char family[97], given[97], middle[97];
			v = text(v, family, sizeof(family), true, false);
			v = text(v, given, sizeof(given), true, false);
			text(v, middle, sizeof(middle), true, false);
			char full[sizeof(family) * 3];
			snprintf(full, sizeof(full), "%s%s%s%s%s", given, *given && *middle ? " " : "", middle,
			        (*given || *middle) && *family ? " " : "", family);
			tx_utf8_copy(names->n, sizeof(names->n), full);
			break;
		}
		case 2:
			text(v, names->org, sizeof(names->org), true, false);
			break;
		case 3:
			text(v, names->nick, sizeof(names->nick), false, false);
			break;
		case 4:
			add_number(r, p, v, c);
			break;
		case 5:
			if (!c->email[0])
				text(v, c->email, sizeof(c->email), false, false);
			break;
		case 6:
			if (!c->note[0])
				text(v, c->note, sizeof(c->note), false, true);
			break;
		case 7:
			if (!r->birthday.month)
				birthday(v, &r->birthday);
			break;
		default: {
			unsigned h, m;
			if (strlen(v) == 4 && sscanf(v, "%2u%2u", &h, &m) == 2 && h < 24 && m < 60)
				r->birthday.remind_at_minute = (int16_t)(h * 60 + m);
			break;
		}
	}
}

static bool finish(struct fw89_contact *c, const struct vcard_names *names) {
	const char *const other[] = {names->n, names->nick, names->org, c->numbers[0].number, c->email};
	for (unsigned i = 0; !c->name[0] && i < sizeof(other) / sizeof(other[0]); i++)
		tx_utf8_copy(c->name, sizeof(c->name), other[i]);
	return c->name[0] != 0;
}

static int next(struct vcard_reader *r, struct fw89_contact *c) {
	int rc;
	while ((rc = read_line(r)) > 0) {
		char *line = r->line;
		if (!r->line_pos && !strncmp(line, "\xEF\xBB\xBF", 3))
			line += 3;
		size_t len = strlen(line);
		while (len && (line[len - 1] == ' ' || line[len - 1] == '\r'))
			line[--len] = 0;
		if (!r->begun && !strncmp(line, VCARD_END_MARK, sizeof(VCARD_END_MARK) - 1))
			return r->err;
		if (!strcasecmp(line, "BEGIN:VCARD")) {
			if (r->begun && r->agent) {
				r->nested++;
				continue;
			}
			if (r->begun)
				return -EBADMSG; /* the card before it has no end */
			r->begun = true;
			r->start = r->line_pos;
			continue;
		}
		if (!r->begun)
			continue;
		if (!strcasecmp(line, "END:VCARD")) {
			if (r->nested) {
				r->nested--;
				r->agent = false;
				continue;
			}
			r->begun = false;
			return r->err ? r->err : finish(c, &r->names) ? 1 : -EBADMSG;
		}
		struct property p;
		if (r->nested || !split(line, &p))
			continue;
		r->agent = !strcasecmp(p.name, "AGENT");
		add_property(r, &p, c, &r->names);
	}
	if (rc < 0)
		return rc;
	r->line[0] = 0;
	bool open = r->begun;
	r->begun = false;
	return r->err ? r->err : open ? -EBADMSG : 0;
}

int vcard_next(struct vcard_reader *r, struct fw89_contact *c) {
	if (!r->in_card) {
		memset(c, 0, sizeof(*c));
		memset(&r->names, 0, sizeof(r->names));
		r->birthday = (struct fw89_birthday){.remind_at_minute = -1};
		r->nested = 0;
		r->agent = r->cut = false;
		if (r->begun)
			r->start = r->line_pos;
	}
	r->filled = false;
	int rc = next(r, c);
	r->in_card = rc == -EAGAIN;
	return rc;
}

/* --- Writing ------------------------------------------------------------------------------ */

struct writer {
	char *buf;
	size_t cap, n;
	unsigned column;
};

static void put(struct writer *w, char c) {
	if (w->n < w->cap)
		w->buf[w->n] = c;
	w->n++;
	w->column++;
}

static void put_text(struct writer *w, const char *s, bool escape) {
	for (; *s; s++) {
		/* Folded between characters, before 75 bytes. */
		if (w->column >= 70 && ((uint8_t)*s & 0xC0) != 0x80) {
			put(w, '\r');
			put(w, '\n');
			w->column = 0;
			put(w, ' ');
		}
		if (escape && strchr("\\,;\n", *s))
			put(w, '\\');
		put(w, *s == '\n' ? 'n' : *s);
	}
}

static void put_line(struct writer *w, const char *key, const char *value, const char *tail) {
	put_text(w, key, false);
	put_text(w, value, true);
	put_text(w, tail, false);
	put(w, '\r');
	put(w, '\n');
	w->column = 0;
}

int vcard_write(
        const struct fw89_contact *c, const struct fw89_birthday *b, char *buf, size_t cap) {
	static const char *const tel[] = {[FW89_PHONE_NUMBER_MOBILE] = "TEL;TYPE=CELL:",
	        [FW89_PHONE_NUMBER_HOME] = "TEL;TYPE=HOME:",
	        [FW89_PHONE_NUMBER_WORK] = "TEL;TYPE=WORK:",
	        [FW89_PHONE_NUMBER_OTHER] = "TEL;TYPE=VOICE:"};
	struct writer w = {.buf = buf, .cap = cap};
	put_line(&w, "BEGIN:VCARD", "", "");
	put_line(&w, "VERSION:3.0", "", "");
	put_line(&w, "FN:", c->name, "");
	put_line(&w, "N:", c->name, ";;;;");
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (c->numbers[i].number[0])
			put_line(&w, tel[c->numbers[i].kind], c->numbers[i].number, "");
	if (c->email[0])
		put_line(&w, "EMAIL:", c->email, "");
	if (c->note[0])
		put_line(&w, "NOTE:", c->note, "");
	if (b->month) {
		char date[24];
		if (b->year)
			snprintf(date, sizeof(date), "%04u-%02u-%02u", b->year, b->month, b->day);
		else
			snprintf(date, sizeof(date), "--%02u%02u", b->month, b->day);
		put_line(&w, "BDAY:", date, "");
		if (b->remind_at_minute >= 0) {
			snprintf(date, sizeof(date), "%02d%02d", b->remind_at_minute / 60, b->remind_at_minute % 60);
			put_line(&w, "X-FW89-REMIND:", date, "");
		}
	}
	put_line(&w, "END:VCARD", "", "");
	return w.n <= cap ? (int)w.n : -E2BIG;
}
