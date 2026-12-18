/* SPDX-License-Identifier: MIT */
/*
 * Bounds of a native's access to a Java array, in 64 bits: off, len and stride come from the
 * MIDlet, and a sum of them in int can wrap past the array's length.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* len elements from off lie within an array of alen. */
static inline bool java_span_ok(int32_t off, int32_t len, int32_t alen) {
	return off >= 0 && len >= 0 && (int64_t)off + len <= alen;
}

/* rows of w elements, stride apart, from off lie within an array of alen. */
static inline bool java_rows_ok(int32_t off, int32_t rows, int32_t stride, int32_t w, int32_t alen) {
	return off >= 0 && rows > 0 && w > 0 && stride >= w &&
	       (int64_t)off + (int64_t)(rows - 1) * stride + w <= alen;
}
