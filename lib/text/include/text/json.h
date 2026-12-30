/* SPDX-License-Identifier: MIT */
/*
 * A strict JSON reader (RFC 8259) for themes, the catalog and system updates. Strings are NUL-terminated and
 * decoded in place, where they can only become shorter, so they stay valid as long as the text. The
 * names of the open objects' members are kept on a stack, so that a name used twice in an object is
 * found.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

struct json_string {
	const char *s;
	size_t len;
};

enum json_type {
	J_OBJECT,
	J_ARRAY,
	J_STRING,
	J_INTEGER,
	J_REAL,
	J_TRUE,
	J_FALSE,
	J_NULL,
};

struct json_value {
	enum json_type type;
	struct json_string str; /* J_STRING */
	int integer;            /* J_INTEGER, magnitude capped at INT_MAX */
};

/* The callbacks (each may be NULL) know their place in the text by a number, "where": the first
   value's is given to json_read(), 0 is anywhere that doesn't matter and is not reported. */
struct json {
	void *ctx;
	/* Before the value of the member name of an object: the value's place. */
	int (*enter)(void *ctx, int where, const struct json_string *name);
	/* After it. */
	void (*member)(
	        void *ctx, int where, const struct json_string *name, const struct json_value *v);
	/* Where to read each element of an array of objects (default 0). */
	int (*item)(void *ctx, int where);
	/* After an element of an array. */
	void (*element)(void *ctx, int where, const struct json_value *v);

	bool bad_names; /* a name twice in an object, or with a NUL */

	/* The reader's own. */
	char *p, *end;
	unsigned depth;
	struct json_string *names;
	size_t names_n, names_cap;
	int error;
};

/* Reads the size bytes at text, which it changes: 0, -EBADMSG or -ENOMEM. The first value is in v.
 */
int json_read(struct json *r, char *text, size_t size, int where, struct json_value *v);

bool json_is(const struct json_string *s, const char *text);
int json_hex_digit(char c);
