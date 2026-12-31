/* SPDX-License-Identifier: MIT */
#include <string.h>
#include <strings.h>

#include "links.h"

#define GROUPS_MAX 8
#define PLUS_MAX   15 /* digits of an international number (E.164) */

static bool digit(char c) {
	return c >= '0' && c <= '9';
}

static bool letter(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (unsigned char)c >= 0x80;
}

/* A written phone number: groups of digits, and the separator before each. */
struct number {
	struct {
		unsigned char digits;
		char before; /* ' ', '-', or ')' after an area code in parentheses */
		const char *end;
	} g[GROUPS_MAX];
	unsigned n;
	bool plus, area; /* area: a code in parentheses */
};

/* Digits after a stop, a colon or a slash: the group belongs to a date, a time or an amount. */
static bool goes_on(const char *p) {
	return *p && strchr(".,:/-", *p) && digit(p[1]);
}

/* Reads the longest run of groups that a number could be written in. */
static void read_groups(const char *p, struct number *w) {
	bool open = false;
	char before = 0;
	memset(w, 0, sizeof(*w));
	if (*p == '+') {
		w->plus = true;
		p++;
	}
	while (w->n < GROUPS_MAX) {
		if (*p == '(' && !w->area && w->n < 2) {
			open = w->area = true;
			p++;
		}
		size_t len = strspn(p, "0123456789");
		if (!len || len > PLUS_MAX || (open && p[len] != ')'))
			break;
		p += len;
		w->g[w->n].digits = (unsigned char)len;
		w->g[w->n].before = before;
		before = 0;
		if (open) {
			open = false;
			before = *p++;
		}
		w->g[w->n++].end = p;
		if (*p == ' ' || *p == '-') {
			if (!before)
				before = *p;
			p++;
		} else if (!before && *p != '(') {
			break;
		}
	}
	/* An area code alone, or one that was never closed, isn't part of it. */
	if (open)
		w->area = false;
}

/* +7 916 123-45-67, +49 30 1234567, +380 (44) 123 45 67 */
static unsigned international(const struct number *w, const char *p) {
	unsigned total = 0, i, small = 0;
	bool russian = p[1] == '7', spaces = true;
	for (i = 0; i < w->n; i++) {
		unsigned len = w->g[i].digits;
		bool space = w->g[i].before == ' ';
		if (russian ? total + len > 11 : total + len > PLUS_MAX)
			break;
		/* What a space parts from a whole number is something else: a time, a sum, a count. */
		if (space && (total >= 11 || (total >= 8 && len == 1)))
			break;
		if (i && space && goes_on(w->g[i].end) && !(w->g[i].end[0] == '-' && i + 1 < w->n))
			break;
		spaces &= !i || space;
		small += i && len != 3;
		total += len;
	}
	if (russian ? total != 11 : total < 8)
		return 0;
	/* +100 200 300 is an amount. */
	return spaces && !small && total < 11 && i > 1 ? 0 : i;
}

/* 8 (800) 555-35-35, 8 916 123 45 67, 8916-123-45-67 */
static unsigned trunk(const struct number *w, const char *p) {
	const char *second = w->g[0].digits > 1 ? p + 1 : w->g[0].end;
	unsigned total = 0, i, area = w->g[0].digits == 1;
	bool spaces = true;
	second += strspn(second, " -(");
	if ((*p != '8' && *p != '7') || !strchr("3489", *second) ||
	        (w->g[0].digits != 1 && w->g[0].digits != 4))
		return 0;
	for (i = 0; i < w->n && total < 11; i++) {
		total += w->g[i].digits;
		spaces &= !i || w->g[i].before == ' ';
	}
	if (total != 11 || i < 2)
		return 0;
	/* With spaces alone it could be sums, so the groups must be a number's. */
	if (spaces && i > 2 &&
	        ((area && w->g[1].digits != 3) ||
	                (w->g[area + 1].digits != 3 && w->g[area + 1].digits != 7)))
		return 0;
	return i;
}

/* (495) 123-45-67, 495 123-45-67, 800-555-3535, 123-45-67 */
static unsigned local(const struct number *w) {
	unsigned total = 0, i;
	bool code = w->area && w->g[1].before == ')';
	for (i = 0; i < w->n && total < 10; i++)
		total += w->g[i].digits;
	if (total == 10 && code)
		return i;
	if (total == 10 && w->g[0].digits == 3 && w->g[1].digits == 3 && w->g[i - 1].before == '-')
		return i;
	if (w->n >= 3 && !w->area && w->g[0].digits == 3 && w->g[1].digits == 2 &&
	        w->g[2].digits == 2 && w->g[1].before == '-' && w->g[2].before == '-')
		return 3;
	return 0;
}

/* The end of a number written in groups that begins at p, or NULL. Only what is clearly a number
 * is taken together: dates, times and lists of sums stay in pieces. */
static const char *written(const char *text, const char *p) {
	struct number w;
	if (p > text && (letter(p[-1]) || digit(p[-1]) || strchr("+.,:/-", p[-1])))
		return NULL;
	read_groups(p, &w);
	if (w.n < 2)
		return NULL;
	unsigned n = w.plus ? international(&w, p) : trunk(&w, p);
	if (!n && !w.plus)
		n = local(&w);
	if (n < 2 || goes_on(w.g[n - 1].end) || letter(*w.g[n - 1].end))
		return NULL;
	return w.g[n - 1].end;
}

static unsigned scheme(const char *text, const char *p) {
	if (!strncmp(p, "https://", 8))
		return 8;
	if (!strncmp(p, "http://", 7))
		return 7;
	bool begins = p == text || !(letter(p[-1]) || digit(p[-1]) || strchr("./@-_", p[-1]));
	return begins && !strncasecmp(p, "www.", 4) ? 4 : 0;
}

unsigned links_find(const char *text, char *buf, size_t size, const char *items[LINKS_MAX]) {
	unsigned n = 0;
	for (const char *p = text; *p && n < LINKS_MAX;) {
		const char *start = p;
		unsigned head = scheme(text, p);
		size_t len;
		if (head) {
			p += strcspn(p, " \r\n\t<>\"");
			len = (size_t)(p - start);
			while (len > head && strchr(".,!?;:)]", start[len - 1]))
				len--;
			if (len <= head)
				continue;
		} else if ((p = written(text, start))) {
			len = (size_t)(p - start);
		} else {
			p = start + (*start == '+');
			size_t digits = strspn(p, "0123456789");
			p += digits;
			if (p == start) {
				p++;
				continue;
			}
			if (digits < 3 || digits > LINKS_DIGITS)
				continue;
			len = (size_t)(p - start);
		}
		if (len >= size)
			break;
		memcpy(buf, start, len);
		buf[len] = 0;
		items[n++] = buf;
		buf += len + 1;
		size -= len + 1;
	}
	return n;
}

bool links_is_url(const char *item) {
	return strstr(item, "://") || !strncasecmp(item, "www.", 4);
}

void links_dialled(const char *item, char number[LINKS_DIGITS + 2]) {
	size_t n = 0;
	for (; *item && n < LINKS_DIGITS + 1; item++)
		if (digit(*item) || *item == '+')
			number[n++] = *item;
	number[n] = 0;
}
