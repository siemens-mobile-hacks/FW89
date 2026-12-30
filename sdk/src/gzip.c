/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <miniz.h>
#include <fw89/system/fetch.h>

static uint32_t little(const unsigned char *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int fetch_gunzip(char **data, size_t *len) {
	const unsigned char *p = (const unsigned char *)*data;
	if (*len < 20 || p[0] != 31 || p[1] != 139 || p[2] != 8 || (p[3] & 0xe0))
		return -EBADMSG;
	size_t end = *len - 8, at = 10;
	if (p[3] & 4) {
		if (end - at < 2)
			return -EBADMSG;
		at += 2 + p[at] + 256u * p[at + 1];
		if (at >= end)
			return -EBADMSG;
	}
	for (unsigned flag = 8; flag <= 16; flag *= 2)
		if (p[3] & flag) {
			const unsigned char *z = memchr(p + at, 0, end - at);
			if (!z)
				return -EBADMSG;
			at = (size_t)(z - p) + 1;
		}
	if (p[3] & 2) {
		if (end - at < 2 || (mz_crc32(0, p, at) & 65535u) != (unsigned)p[at] + 256u * p[at + 1])
			return -EBADMSG;
		at += 2;
	}
	if (at >= end)
		return -EBADMSG;
	size_t size = little(p + end + 4);
	if (size > FETCH_MAX)
		return -EFBIG;
	char *out = malloc(size + 1);
	tinfl_decompressor *inf = malloc(sizeof(*inf));
	if (!out || !inf) {
		free(out);
		free(inf);
		return -ENOMEM;
	}
	tinfl_init(inf);
	size_t n = end - at, written = size + 1;
	tinfl_status st = tinfl_decompress(inf, p + at, &n, (unsigned char *)out, (unsigned char *)out,
	        &written, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
	free(inf);
	if (st != TINFL_STATUS_DONE || n != end - at || written != size ||
	        mz_crc32(0, (unsigned char *)out, written) != little(p + end)) {
		free(out);
		return -EBADMSG;
	}
	out[size] = 0;
	free(*data);
	*data = out;
	*len = size;
	return 0;
}
