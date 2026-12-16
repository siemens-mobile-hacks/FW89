/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include "miniz.h"

#include "gfx.h"

/* The IDAT bytes are already joined. Inflate directly into the exact space
 * for the scanlines. Keep tinfl's tables off the VM thread's stack. */
uint8_t *gfx_png_inflate(const uint8_t *src, size_t len, size_t need) {
	if (!src || !len || !need)
		return NULL;
	tinfl_decompressor *d = malloc(sizeof(*d));
	if (!d)
		return NULL;
	uint8_t *raw = malloc(need);
	if (raw) {
		size_t written = need;
		tinfl_init(d);
		tinfl_status status = tinfl_decompress(d, src, &len, raw, raw, &written,
		        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
		/* Like the Java reader and the previous native path, tolerate a bad
		 * Adler checksum only after a complete stream of the expected size. */
		if (written != need || (status != TINFL_STATUS_DONE &&
		        status != TINFL_STATUS_ADLER32_MISMATCH)) {
			free(raw);
			raw = NULL;
		}
	}
	free(d);
	return raw;
}
