/* SPDX-License-Identifier: MIT */
/* fw89_inflate (fw89/app.h) on miniz's tinfl, straight into the caller's buffer. */
#include <fw89/system/app.h>
#include <fw89/archive.h>
#include <errno.h>
#include <stdlib.h>

#include "miniz.h"

#include <fw89/app.h>

long fw89_inflate(void *out, size_t out_len, const void *in, size_t in_len) {
	unsigned char none; /* tinfl wants an address also when there is no room */
	unsigned char *dst = out_len ? out : &none;
	size_t got = out_len;
	tinfl_decompressor *d = malloc(sizeof(*d)); /* 11 KB: not for a stack */
	if (!d)
		return -ENOMEM;
	tinfl_init(d);
	tinfl_status status = tinfl_decompress(
	        d, in, &in_len, dst, dst, &got, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
	free(d);
	return status == TINFL_STATUS_DONE ? (long)got :
	        status == TINFL_STATUS_HAS_MORE_OUTPUT ? -ENOSPC : -EINVAL;
}

int fw89_archive_inflate(const void *input, size_t size, void *output, size_t cap) {
	if (!input || !size || (cap && !output) || cap > INT32_MAX)
		return -EINVAL;
	uintptr_t a = (uintptr_t)input, b = (uintptr_t)output;
	if (cap && (a <= b ? b - a < size : a - b < cap))
		return -EINVAL;
	return (int)fw89_inflate(output, cap, input, size);
}
