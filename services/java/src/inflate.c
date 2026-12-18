/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include "miniz.h"

#include "inflate.h"

/* The PNG dimensions or ZIP directory give us the output size up front.
 * Keep tinfl's tables off the VM thread's stack. */
uint8_t *java_inflate(const uint8_t *src, size_t len, size_t need, enum java_compression format) {
	if (!src || !len || !need)
		return NULL;
	tinfl_decompressor *d = malloc(sizeof(*d));
	if (!d)
		return NULL;
	uint8_t *raw = malloc(need);
	if (raw && java_native_sample)
		java_native_sample();
	if (raw) {
		size_t written = need;
		unsigned flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
		if (format == JAVA_IDAT)
			flags |= TINFL_FLAG_PARSE_ZLIB_HEADER;
		tinfl_init(d);
		tinfl_status status = tinfl_decompress(d, src, &len, raw, raw, &written, flags);
		/* Like the Java reader and the previous native path, tolerate a bad
		 * Adler checksum only after a complete stream of the expected size. */
		int bad_sum = format == JAVA_IDAT && status == TINFL_STATUS_ADLER32_MISMATCH;
		if (written != need || (status != TINFL_STATUS_DONE && !bad_sum)) {
			free(raw);
			raw = NULL;
		}
	}
	free(d);
	return raw;
}
