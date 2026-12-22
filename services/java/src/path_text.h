/* SPDX-License-Identifier: MIT */
/* File names between the phone's UTF-8 and Java's UTF-16. */
#pragma once

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

/* The len units as a UTF-8 path in out (max bytes with the NUL): its length, -ENAMETOOLONG when
   it does not fit whole, or -EINVAL when it is empty or has a NUL in it. A path that fails is
   never cut: the cut one names another file. A surrogate becomes three bytes, as the VM's own
   strings have it. */
static inline int java_path_utf8(const uint16_t *s, size_t len, char *out, size_t max) {
	size_t n = 0;

	for (size_t i = 0; i < len; i++) {
		unsigned c = s[i];
		size_t size = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
		if (c == 0)
			return -EINVAL;
		if (size >= max - n)
			return -ENAMETOOLONG;
		if (size == 1) {
			out[n++] = (char)c;
		} else if (size == 2) {
			out[n++] = (char)(0xc0 | c >> 6);
			out[n++] = (char)(0x80 | (c & 0x3f));
		} else {
			out[n++] = (char)(0xe0 | c >> 12);
			out[n++] = (char)(0x80 | (c >> 6 & 0x3f));
			out[n++] = (char)(0x80 | (c & 0x3f));
		}
	}
	out[n] = 0;
	return n ? (int)n : -EINVAL;
}

/* The UTF-8 path as UTF-16 with a NUL: at most as many units as s has bytes. A byte that is not
   UTF-8 stands for itself. */
static inline void java_path_utf16(const char *s, uint16_t *out) {
	const uint8_t *p = (const uint8_t *)s;

	while (*p) {
		uint32_t c = *p++;
		int more = c >= 0xf0 && c < 0xf8 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc0 && c < 0xe0;
		int have = 0;
		while (have < more && (p[have] & 0xc0) == 0x80)
			have++;
		if (more && have == more) {
			c &= 0x3fu >> more;
			while (have-- > 0)
				c = c << 6 | (*p++ & 0x3f);
		}
		if (c >= 0x10000) {
			c -= 0x10000;
			*out++ = (uint16_t)(0xd800 | (c >> 10 & 0x3ff));
			c = 0xdc00 | (c & 0x3ff);
		}
		*out++ = (uint16_t)c;
	}
	*out = 0;
}
