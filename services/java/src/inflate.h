/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>

enum java_compression {
	JAVA_DEFLATE, /* a ZIP entry */
	JAVA_IDAT     /* PNG's zlib stream */
};

/* Produce exactly need bytes. Caller frees the result. NULL on failure. */
uint8_t *java_inflate(const uint8_t *src, size_t len, size_t need, enum java_compression format);
