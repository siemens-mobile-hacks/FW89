/* SPDX-License-Identifier: MIT */
/*
 * tagfuzz [--iterations N] FILE...
 * Parses mutated in-memory copies of each file and streams the picture found, so ASan and
 * UBSan see every path. Mutations: random bytes, 32-bit size fields set to extreme values,
 * truncation, and duplicated ranges. Deterministic (fixed seeds).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tags/tags.h"

struct mem {
	const uint8_t *data;
	size_t size;
};

static ssize_t mem_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	struct mem *m = ctx;

	if (off >= m->size)
		return 0;
	if (n > m->size - off)
		n = (size_t)(m->size - off);
	memcpy(buf, m->data + off, n);
	return (ssize_t)n;
}

static uint32_t rng_state;

static uint32_t rnd(void) {
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static void mutate(uint8_t *d, size_t *n, size_t cap) {
	unsigned k, count = 1 + rnd() % 8;
	static const uint32_t extremes[] = {0, 1, 7, 8, 0x7F, 0x80, 0xFF, 0x7FFFFFFF, 0x80000000,
	        0xFFFFFFFF, 0xFFFFFFF0, 0x0FFFFFFF};

	for (k = 0; k < count && *n > 0; k++) {
		size_t at = rnd() % *n;
		switch (rnd() % 5) {
			case 0:
				d[at] = (uint8_t)rnd();
				break;
			case 1:
				if (at + 4 <= *n) {
					uint32_t v = extremes[rnd() % (sizeof(extremes) / sizeof(extremes[0]))];
					memcpy(d + at, &v, 4);
				}
				break;
			case 2:
				*n = at;
				break;
			case 3: {
				size_t len = 1 + rnd() % 64;
				if (at + len <= *n && *n + len <= cap) {
					memmove(d + at + len, d + at, *n - at);
					*n += len;
				}
				break;
			}
			default:
				d[at] ^= (uint8_t)(1u << (rnd() % 8));
				break;
		}
	}
}

static int run(const uint8_t *data, size_t size) {
	struct mem m = {data, size};
	struct tags_io io = {mem_pread, &m, size};
	struct tags_options opt;
	struct tags t;
	uint8_t buf[777];

	tags_options_default(&opt);
	opt.legacy = (uint8_t)(rnd() & 1);
	tags_read(&io, &opt, &t);
	if (t.has_picture) {
		struct tags_picture_stream s;
		uint64_t total = 0;
		ssize_t r;
		tags_picture_open(&s, &io, &t.picture);
		while ((r = tags_picture_read(&s, buf, sizeof(buf))) > 0)
			total += (uint64_t)r;
		if (total > t.picture.length) {
			fprintf(stderr, "picture stream gave %llu bytes, length %u\n",
			        (unsigned long long)total, t.picture.length);
			return 1;
		}
	}
	if (memchr(t.title, 0, sizeof(t.title)) == NULL || memchr(t.genre, 0, sizeof(t.genre)) == NULL)
		return 1;
	return 0;
}

int main(int argc, char **argv) {
	unsigned iterations = 100;
	int i, failed = 0, files = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
			iterations = (unsigned)atoi(argv[++i]);
			continue;
		}
		FILE *f = fopen(argv[i], "rb");
		if (!f) {
			perror(argv[i]);
			return 1;
		}
		fseek(f, 0, SEEK_END);
		long len = ftell(f);
		fseek(f, 0, SEEK_SET);
		size_t size = len > 0 ? (size_t)len : 0, cap = size + 4096;
		uint8_t *orig = malloc(size + 1), *d = malloc(cap);
		if (!orig || !d || fread(orig, 1, size, f) != size) {
			fclose(f);
			return 1;
		}
		fclose(f);
		files++;
		failed |= run(orig, size);
		for (unsigned it = 0; it < iterations; it++) {
			size_t n = size;
			rng_state = 0x9E3779B9u ^ (it * 2654435761u) ^ (uint32_t)size;
			memcpy(d, orig, size);
			mutate(d, &n, cap);
			if (run(d, n)) {
				fprintf(stderr, "%s: iteration %u failed\n", argv[i], it);
				failed = 1;
			}
		}
		free(orig);
		free(d);
	}
	printf("tagfuzz: %d files x %u mutations\n", files, iterations);
	return failed;
}
