/* SPDX-License-Identifier: MIT */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/archive.h>
#include "pdf.h"

static int list(void *ctx, const char *name, int64_t size) {
	(void)ctx;
	printf("%s %" PRId64 "\n", name, size);
	return 0;
}
static bool cancel(void *ctx) {
	unsigned *calls = ctx;
	return ++*calls > 1;
}

int main(int argc, char **argv) {
	if (argc == 5) {
		unsigned calls = 0;
		return fw89_archive_read(argv[1], argv[2], -1, NULL, cancel, &calls) != 0;
	}
	if (argc == 3)
		return fw89_archive_zip(argv[2], NULL, NULL) != 0;
	if (argc == 2) {
		struct pdf *d = pdf_open(argv[1]);
		if (!d)
			return 1;
		for (unsigned i = 0; i < pdf_pages(d); i++) {
			char *s = pdf_text(d, i);
			printf("[%u]%s", i, s ? s : "");
			size_t len;
			const void *scan = pdf_scan(d, i, &len);
			if (scan)
				fwrite(scan, 1, len, stdout);
			free(s);
		}
		pdf_close(d);
		return 0;
	}
	if (argc != 4)
		return 2;
	return fw89_archive_read(argv[1], strcmp(argv[2], "-") ? argv[2] : NULL, atoi(argv[3]), list,
	               NULL, NULL) != 0;
}
