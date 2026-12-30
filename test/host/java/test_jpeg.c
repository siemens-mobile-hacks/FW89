/* SPDX-License-Identifier: MIT */
/*
 * services/java/src/jpeg.c on the host: test/host/java/data/halves.jpg (16 x 8, red left, blue
 * right, baseline) and its progressive twin.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "jpeg.h"

static int failed, samples;

static void sample(void) {
	samples++;
}

static void check(const char *what, int ok) {
	printf("%s %s\n", ok ? "ok" : "FAIL", what);
	failed += !ok;
}

static uint8_t *load(const char *name, size_t *len) {
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", DATA_DIR, name);
	FILE *f = fopen(path, "rb");
	uint8_t *d = malloc(4096);
	*len = f && d ? fread(d, 1, 4096, f) : 0;
	if (f)
		fclose(f);
	return d;
}

static int near(uint32_t px, unsigned r, unsigned g, unsigned b) {
	int dr = (int)(px >> 16 & 0xFF) - (int)r, dg = (int)(px >> 8 & 0xFF) - (int)g;
	int db = (int)(px & 0xFF) - (int)b;
	return px >> 24 == 0xFF && abs(dr) < 24 && abs(dg) < 24 && abs(db) < 24;
}

int main(void) {
	size_t len, plen;
	uint8_t *d = load("halves.jpg", &len), *p = load("halves-progressive.jpg", &plen);
	int w = 0, h = 0;
	uint32_t px[16 * 8];

	check("data", len > 100 && plen > 100);
	check("size", java_jpeg_decode(d, len, NULL, &w, &h, sample) == 0 && w == 16 && h == 8);
	check("decode", java_jpeg_decode(d, len, px, &w, &h, sample) == 0);
	check("red left", near(px[0], 220, 20, 20) && near(px[7 * 16 + 6], 220, 20, 20));
	check("blue right", near(px[15], 20, 20, 220) && near(px[7 * 16 + 9], 20, 20, 220));
	w = 8;
	check("wrong size refused", java_jpeg_decode(d, len, px, &w, &h, sample) == -1);
	w = 0;
	check("progressive size",
	        java_jpeg_decode(p, plen, NULL, &w, &h, sample) == 0 && w == 16 && h == 8);
	check("progressive", java_jpeg_decode(p, plen, px, &w, &h, sample) == 0 &&
	                             near(px[0], 220, 20, 20) && near(px[15], 20, 20, 220));
	check("truncated refused", java_jpeg_decode(d, 40, NULL, &w, &h, sample) == -1);
	check("not a jpeg",
	        java_jpeg_decode((const uint8_t *)"\x89PNG\r\n\x1a\n", 8, NULL, &w, &h, sample) == -1);
	check("only full decodes sample memory", samples == 2);
	free(d);
	free(p);
	printf("test_jpeg: %s\n", failed ? "FAILED" : "all passed");
	return failed ? 1 : 0;
}
