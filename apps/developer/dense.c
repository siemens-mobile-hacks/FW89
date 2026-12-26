/* SPDX-License-Identifier: MIT */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dense.h"

#define LINE_WORDS 8
#define REG_ROWS   16

struct out {
	char *buf;
	size_t size, len;
	unsigned per_line; /* words a line */
	uint32_t regs[16];
	unsigned held, first;       /* registers read but not written yet, from r<first> */
	uint32_t rows[REG_ROWS][4]; /* the register lines written */
	uint8_t row_first[REG_ROWS];
	unsigned nrows;
	uint32_t next, last[4]; /* the stack: the next line's address, the words of the last one */
	bool stack, same;
	bool stamped;
	unsigned since; /* the time of day at 0 seconds up, by the last stamp written whole */
};

__attribute__((format(__printf__, 2, 3))) static void put(struct out *o, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(o->buf + o->len, o->size - o->len, fmt, ap);
	va_end(ap);
	if (n > 0)
		o->len += (size_t)n < o->size - o->len ? (size_t)n : o->size - o->len - 1;
}

/* Up to max words of 8 hex digits, each after optional "NAME:" and spaces: how many, or 0 when
   something else is in the line. */
static unsigned words(const char *s, const char *end, bool named, uint32_t *w, unsigned max) {
	unsigned n = 0;
	for (;;) {
		while (s < end && *s == ' ')
			s++;
		if (s == end)
			return n;
		const char *colon = named ? memchr(s, ':', (size_t)(end - s)) : NULL;
		if (colon && colon - s <= 4)
			for (s = colon + 1; s < end && *s == ' ';)
				s++;
		char hex[9] = "";
		unsigned k = 0;
		while (s < end && k < 8 && isxdigit((unsigned char)*s))
			hex[k++] = *s++;
		if (k != 8 || n == max || (s < end && *s != ' '))
			return 0;
		w[n++] = (uint32_t)strtoul(hex, NULL, 16);
	}
}

static void put_words(struct out *o, const uint32_t *w, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		put(o, " %08lx", (unsigned long)w[i]);
	put(o, "\n");
}

static void flush_regs(struct out *o) {
	for (unsigned at = 0; at < o->held; at += o->per_line) {
		unsigned n = o->held - at < o->per_line ? o->held - at : o->per_line;
		unsigned first = o->first + at, i = 0;
		uint32_t row[4] = {0};
		memcpy(row, o->regs + at, n * sizeof(row[0]));
		while (i < o->nrows && (o->row_first[i] != first || memcmp(o->rows[i], row, sizeof(row))))
			i++;
		if (i < o->nrows)
			continue;
		if (o->nrows < REG_ROWS) {
			memcpy(o->rows[o->nrows], row, sizeof(row));
			o->row_first[o->nrows++] = (uint8_t)first;
		}
		put(o, "r%-2u", first);
		put_words(o, row, n);
	}
	o->held = 0;
}

static void add_regs(struct out *o, unsigned first, const uint32_t *w, unsigned n) {
	if (o->held && (first != o->first + o->held || o->held + n > 16))
		flush_regs(o);
	if (!o->held)
		o->first = first;
	memcpy(o->regs + o->held, w, n * sizeof(w[0]));
	o->held += n;
	if (o->held % 4 == 0)
		flush_regs(o);
}

static void add_stack(struct out *o, uint32_t addr, const uint32_t *w, unsigned n) {
	if (!o->stack || addr != o->next || (addr & 0xFFFu) < 4 * n) {
		put(o, "stack %08lx\n", (unsigned long)addr);
		o->stack = true;
		o->same = false;
		memset(o->last, 0, sizeof(o->last));
		o->last[0] = ~w[0];
	}
	for (unsigned at = 0; at < n; at += o->per_line) {
		unsigned k = n - at < o->per_line ? n - at : o->per_line;
		if (k == o->per_line && !memcmp(o->last, w + at, k * sizeof(w[0]))) {
			if (!o->same)
				put(o, "*\n");
			o->same = true;
			continue;
		}
		o->same = false;
		memcpy(o->last, w + at, k * sizeof(w[0]));
		put(o, "%03lx", (unsigned long)((addr + 4 * at) & 0xFFFu));
		put_words(o, w + at, k);
	}
	o->next = addr + 4 * n;
}

/* The text after "YYYY-MM-DD HH:MM:SS up=", or NULL. */
static const char *after_stamp(const char *s, const char *end) {
	for (const char *f = "dddd-dd-dd dd:dd:dd up="; *f; f++, s++)
		if (s >= end || (*f == 'd' ? !isdigit((unsigned char)*s) : *s != *f))
			return NULL;
	return s;
}

/* Whether the stamp of line s, whose seconds up are at up, has to stay whole: the first one, and
   one after the clock was set. */
static bool whole_stamp(struct out *o, const char *s, const char *up) {
	const unsigned day = 86400;
	unsigned at =
	        (unsigned)atoi(s + 11) * 3600 + (unsigned)atoi(s + 14) * 60 + (unsigned)atoi(s + 17);
	unsigned since = (at + day - (unsigned)(strtoul(up, NULL, 10) % day)) % day;
	unsigned moved = (since + day - o->since) % day;
	if (o->stamped && (moved <= 1 || moved == day - 1))
		return false;
	o->stamped = true;
	o->since = since;
	return true;
}

/* The text after "TAG: " when TAG is a function of NuttX's dump, else NULL. */
static const char *after_tag(const char *s, const char *end, char tag[24]) {
	static const char *const tags[] = {"dump_assert_info", "up_dump_register", "dump_stackinfo",
	        "stack_dump", "dump_tasks", "dump_task"};
	for (unsigned i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		size_t n = strlen(tags[i]);
		if ((size_t)(end - s) > n + 1 && !memcmp(s, tags[i], n) && s[n] == ':' && s[n + 1] == ' ') {
			snprintf(tag, 24, "%s", tags[i]);
			return s + n + 2;
		}
	}
	return NULL;
}

/* A line of NuttX's dump; false when it has to stay as it is. */
static void dump_line(struct out *o, const char *tag, const char *s, const char *end) {
	static const char *const starts[] = {"R0:", "R4:", "R8:", "IP:"};
	uint32_t w[LINE_WORDS];
	unsigned n;
	if (!strcmp(tag, "up_dump_register"))
		for (unsigned i = 0; i < 4; i++)
			if (end - s > 3 && !memcmp(s, starts[i], 3) && (n = words(s, end, true, w, 4)) == 4) {
				add_regs(o, 4 * i, w, n);
				return;
			}
	if (!strcmp(tag, "stack_dump") && end - s > 12 && !memcmp(s, "0x", 2) && s[10] == ':' &&
	        (n = words(s + 11, end, false, w, LINE_WORDS)) > 0) {
		add_stack(o, (uint32_t)strtoul(s, NULL, 16), w, n);
		return;
	}
	/* The table of tasks is padded for a wide terminal. */
	flush_regs(o);
	/* "User Stack:", then its base, size and sp. */
	if (!strcmp(tag, "dump_stackinfo") && s[0] == ' ' && o->len && o->len + 1 < o->size &&
	        o->buf[o->len - 1] == '\n')
		o->buf[o->len - 1] = ' ';
	bool space = true;
	for (; s < end; s++) {
		if (*s != ' ' || !space)
			put(o, "%c", *s);
		space = *s == ' ';
	}
	put(o, "\n");
}

void dense(const char *text, char *out, size_t size, bool wide) {
	struct out o = {.buf = out, .size = size, .per_line = wide ? 4 : 2};
	if (!size)
		return;
	out[0] = 0;
	for (const char *s = text, *end; *s; s = *end ? end + 1 : end) {
		char tag[24];
		uint32_t w[2];
		end = s + strcspn(s, "\n");
		if (end == s)
			continue;
		const char *up = after_stamp(s, end);
		const char *rest = up ? memchr(up, ' ', (size_t)(end - up)) : NULL;
		const char *dumped = rest ? after_tag(rest + 1, end, tag) : NULL;
		if (dumped) {
			dump_line(&o, tag, dumped, end);
			continue;
		}
		if (s[0] == 'r' && isdigit((unsigned char)s[1]) && end - s > 3) {
			unsigned first = (unsigned)strtoul(s + 1, NULL, 10);
			if (first < 16 && words(s + 3, end, false, w, 2) == 2) {
				add_regs(&o, first, w, 2);
				continue;
			}
		}
		flush_regs(&o);
		o.stack = false;
		if (rest && !whole_stamp(&o, s, up))
			s = up;
		put(&o, "%.*s\n", (int)(end - s), s);
	}
	flush_regs(&o);
}
