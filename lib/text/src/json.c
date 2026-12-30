/* SPDX-License-Identifier: MIT */
#include <text/json.h>

#include <errno.h>
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <text/text.h>

#define DEPTH_MAX 32

bool json_is(const struct json_string *s, const char *text) {
	return s->len == strlen(text) && !memcmp(s->s, text, s->len);
}

static bool failed(struct json *r, int error) {
	if (!r->error)
		r->error = error;
	return false;
}

static void skip_space(struct json *r) {
	while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
		r->p++;
}

static bool take(struct json *r, char c) {
	if (r->p >= r->end || *r->p != c)
		return false;
	r->p++;
	return true;
}

int json_hex_digit(char c) {
	return c >= '0' && c <= '9'   ? c - '0'
	       : c >= 'a' && c <= 'f' ? c - 'a' + 10
	       : c >= 'A' && c <= 'F' ? c - 'A' + 10
	                              : -1;
}

/* The four digits of a \u escape, or -1. */
static int32_t unicode_escape(struct json *r) {
	int32_t v = 0;
	if (r->end - r->p < 4)
		return -1;
	for (int i = 0; i < 4; i++) {
		int d = json_hex_digit(r->p[i]);
		if (d < 0)
			return -1;
		v = v << 4 | d;
	}
	r->p += 4;
	return v;
}

/* After the opening quote. */
static bool read_string(struct json *r, struct json_string *out) {
	char *to = r->p;
	out->s = to;
	while (r->p < r->end) {
		char c = *r->p++;
		if (c == '"') {
			out->len = (size_t)(to - out->s);
			*to = 0;
			return true;
		}
		if ((unsigned char)c < 0x20)
			break;
		if (c != '\\') {
			*to++ = c;
			continue;
		}
		if (r->p >= r->end)
			break;
		c = *r->p++;
		static const char from[] = "\"\\/bfnrt", plain[] = "\"\\/\b\f\n\r\t";
		const char *at = c ? strchr(from, c) : NULL;
		if (at) {
			*to++ = plain[at - from];
			continue;
		}
		int32_t cp = c == 'u' ? unicode_escape(r) : -1;
		if (cp < 0)
			break;
		if (cp >= 0xD800 && cp < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' &&
		        r->p[1] == 'u') {
			char *back = r->p;
			r->p += 2;
			int32_t low = unicode_escape(r);
			if (low >= 0xDC00 && low < 0xE000)
				cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
			else
				r->p = back;
		}
		if (cp >= 0xD800 && cp < 0xE000)
			cp = 0xFFFD;
		char utf8[4];
		size_t n = (size_t)tx_utf8_encode((uint32_t)cp, utf8);
		memcpy(to, utf8, n);
		to += n;
	}
	return failed(r, -EBADMSG);
}

static bool digits(struct json *r) {
	char *start = r->p;
	while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
		r->p++;
	return r->p > start;
}

static bool read_number(struct json *r, struct json_value *v) {
	bool minus = take(r, '-');
	char *start = r->p;
	if (!digits(r) || (*start == '0' && r->p - start > 1))
		return failed(r, -EBADMSG);
	v->type = J_INTEGER;
	v->integer = 0;
	for (char *c = start; c < r->p; c++) {
		int digit = *c - '0';
		if (v->integer > (INT_MAX - digit) / 10) {
			v->integer = INT_MAX;
			break;
		}
		v->integer = v->integer * 10 + digit;
	}
	if (minus)
		v->integer = -v->integer;
	if (take(r, '.')) {
		v->type = J_REAL;
		if (!digits(r))
			return failed(r, -EBADMSG);
	}
	if (take(r, 'e') || take(r, 'E')) {
		v->type = J_REAL;
		if (!take(r, '+'))
			take(r, '-');
		if (!digits(r))
			return failed(r, -EBADMSG);
	}
	return true;
}

static bool read_word(struct json *r, const char *word) {
	size_t n = strlen(word);
	if ((size_t)(r->end - r->p) < n || memcmp(r->p, word, n))
		return failed(r, -EBADMSG);
	r->p += n;
	return true;
}

static int compare_strings(const void *a, const void *b) {
	const struct json_string *x = a, *y = b;
	int d = memcmp(x->s, y->s, x->len < y->len ? x->len : y->len);
	return d ? d : (x->len > y->len) - (x->len < y->len);
}

static bool push_name(struct json *r, const struct json_string *name) {
	if (r->names_n == r->names_cap) {
		size_t cap = r->names_cap ? r->names_cap * 2 : 64;
		struct json_string *more = realloc(r->names, cap * sizeof(*more));
		if (!more)
			return failed(r, -ENOMEM);
		r->names = more;
		r->names_cap = cap;
	}
	r->names[r->names_n++] = *name;
	return true;
}

static bool read_value(struct json *r, int where, struct json_value *v);

static bool read_object(struct json *r, int where) {
	size_t first = r->names_n;
	skip_space(r);
	if (take(r, '}'))
		return true;
	do {
		struct json_string name;
		struct json_value v;
		skip_space(r);
		if (!take(r, '"'))
			return failed(r, -EBADMSG);
		if (!read_string(r, &name) || !push_name(r, &name))
			return false;
		skip_space(r);
		if (!take(r, ':'))
			return failed(r, -EBADMSG);
		if (!read_value(r, r->enter ? r->enter(r->ctx, where, &name) : 0, &v))
			return false;
		if (where && r->member)
			r->member(r->ctx, where, &name, &v);
		skip_space(r);
	} while (take(r, ','));
	if (!take(r, '}'))
		return failed(r, -EBADMSG);
	qsort(r->names + first, r->names_n - first, sizeof(r->names[0]), compare_strings);
	for (size_t i = first; i < r->names_n; i++)
		if (memchr(r->names[i].s, 0, r->names[i].len) ||
		        (i > first && !compare_strings(&r->names[i - 1], &r->names[i])))
			r->bad_names = true;
	r->names_n = first;
	return true;
}

static bool read_array(struct json *r, int where) {
	skip_space(r);
	if (take(r, ']'))
		return true;
	do {
		struct json_value v;
		if (!read_value(r, r->item ? r->item(r->ctx, where) : 0, &v))
			return false;
		if (where && r->element)
			r->element(r->ctx, where, &v);
		skip_space(r);
	} while (take(r, ','));
	return take(r, ']') || failed(r, -EBADMSG);
}

static bool read_value(struct json *r, int where, struct json_value *v) {
	skip_space(r);
	if (r->p >= r->end || r->depth >= DEPTH_MAX)
		return failed(r, -EBADMSG);
	bool ok;
	switch (*r->p) {
		case '{':
		case '[':
			v->type = *r->p++ == '{' ? J_OBJECT : J_ARRAY;
			r->depth++;
			ok = v->type == J_OBJECT ? read_object(r, where) : read_array(r, where);
			r->depth--;
			return ok;
		case '"':
			r->p++;
			v->type = J_STRING;
			return read_string(r, &v->str);
		case 't':
			v->type = J_TRUE;
			return read_word(r, "true");
		case 'f':
			v->type = J_FALSE;
			return read_word(r, "false");
		case 'n':
			v->type = J_NULL;
			return read_word(r, "null");
		default:
			return read_number(r, v);
	}
}

int json_read(struct json *r, char *text, size_t size, int where, struct json_value *v) {
	if (!size || memchr(text, 0, size) || !tx_utf8_valid(text, size))
		return -EBADMSG;
	r->p = text;
	r->end = text + size;
	if (read_value(r, where, v)) {
		skip_space(r);
		if (r->p != r->end)
			failed(r, -EBADMSG);
	}
	free(r->names);
	r->names = NULL;
	return r->error;
}
