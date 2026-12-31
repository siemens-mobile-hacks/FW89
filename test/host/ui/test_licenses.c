/* SPDX-License-Identifier: MIT */
/*
 * The host test's licence texts (tools/licenses/gen_licenses.py) are kept packed: each one unpacked with
 * fw89_license_unpack (fw89_inflate, sdk/src/inflate.c, lodepng; the shared texts put back) is
 * byte for byte the text the generator wrote
 * (fw89_licenses_plain.c, --plain). Too small a buffer and data that isn't deflate are refused.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/app.h>

#include "fw89_licenses.h"

extern const char *const fw89_license_plain[];

int main(void) {
	static const unsigned char junk[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x13};
	unsigned fails = 0;
	size_t total = 0, packed = 0;

	for (unsigned i = 0; i < fw89_license_count; i++) {
		const struct fw89_license *l = &fw89_licenses[i];
		size_t n = strlen(fw89_license_plain[i]);
		char *buf = malloc(n + 1);
		long got = buf ? fw89_license_unpack(i, buf, l->size) : -ENOMEM;

		if (l->size != n || got != (long)n || memcmp(buf, fw89_license_plain[i], n)) {
			printf("FAIL %s: size %u, plain %zu, unpacked %ld\n", l->name, l->size, n, got);
			fails++;
		} else if (n && fw89_license_unpack(i, buf, n - 1) != -EINVAL) {
			printf("FAIL %s: unpacked into %zu bytes\n", l->name, n - 1);
			fails++;
		}
		total += n;
		packed += l->packed;
		free(buf);
	}
	char out[64];
	if (fw89_inflate(out, sizeof(out), junk, sizeof(junk)) != -EINVAL) {
		printf("FAIL junk unpacked\n");
		fails++;
	}
	printf("%u licences, %zu bytes packed into %zu: %s\n", fw89_license_count, total, packed,
	       fails ? "FAIL" : "ok");
	return fails != 0;
}
