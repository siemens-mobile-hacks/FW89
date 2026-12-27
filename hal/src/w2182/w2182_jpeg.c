/* SPDX-License-Identifier: MIT */
/* Whether what the W2182's encoder left is a whole picture (doc/hw/s75-camera.md, "The encoder"). */
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "w2182-capture.h"

/* ITU-T T.81 tables K.3 and K.5, which the chip uses for all three components: how many codes
 * there are of each length, and their symbols. */
static const uint8_t dc_counts[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1};
static const uint8_t dc_symbols[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_counts[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125};
static const uint8_t ac_symbols[] = {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31,
        0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23,
        0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16,
        0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38,
        0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57,
        0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76,
        0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94,
        0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
        0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
        0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3,
        0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
        0xf9, 0xfa};

#define FAST 9u

struct table {
	uint16_t fast[1u << FAST]; /* length << 8 | symbol for the next FAST bits; 0: longer */
	uint32_t end[17];          /* past the last code of a length, as the top bits of 16 */
	int32_t offset[17];        /* symbol index minus code */
	const uint8_t *symbols;
};

struct reader {
	const uint8_t *data;
	uint32_t n, at;
	uint32_t bits; /* the next ones at the top */
	int have;
	bool marker;
};

static void table_init(struct table *t, const uint8_t counts[16], const uint8_t *symbols) {
	uint32_t code = 0;
	unsigned int k = 0;
	memset(t, 0, sizeof(*t));
	t->symbols = symbols;
	for (unsigned int length = 1; length <= 16; length++) {
		t->offset[length] = (int32_t)k - (int32_t)code;
		for (unsigned int i = 0; i < counts[length - 1]; i++, code++, k++) {
			if (length > FAST)
				continue;
			uint32_t first = code << (FAST - length);
			for (uint32_t j = 0; j < 1u << (FAST - length); j++)
				t->fast[first + j] = (uint16_t)(length << 8 | symbols[k]);
		}
		t->end[length] = code << (16 - length);
		code <<= 1;
	}
}

/* 25 bits or more, zeros past the data's end; have then counts only the real ones. */
static void fill(struct reader *r) {
	while (r->have <= 24 && !r->marker && r->at < r->n) {
		uint8_t byte = r->data[r->at];
		if (byte == 0xff) {
			if (r->at + 1 >= r->n || r->data[r->at + 1]) {
				r->marker = true;
				return;
			}
			r->at++;
		}
		r->at++;
		r->bits |= (uint32_t)byte << (24 - r->have);
		r->have += 8;
	}
}

static void drop(struct reader *r, unsigned int n) {
	r->bits <<= n;
	r->have -= (int)n;
}

static int symbol(struct reader *r, const struct table *t) {
	fill(r);
	uint32_t entry = t->fast[r->bits >> (32 - FAST)];
	if (entry) {
		drop(r, entry >> 8);
		return entry & 255;
	}
	uint32_t next = r->bits >> 16;
	for (unsigned int length = FAST + 1; length <= 16; length++) {
		if (next < t->end[length]) {
			int32_t k = (int32_t)(next >> (16 - length)) + t->offset[length];
			drop(r, length);
			return t->symbols[k];
		}
	}
	return -1;
}

static int block(struct reader *r, const struct table *dc, const struct table *ac, int *level) {
	int size = symbol(r, dc);
	if (size < 0)
		return -1;
	if (size) {
		fill(r);
		int value = (int)(r->bits >> (32 - size));
		*level += value >> (size - 1) ? value : value - (1 << size) + 1;
		drop(r, (unsigned int)size);
	}
	/* 8 x 128 with a divisor of 1, and the rounding of the sums. */
	if (*level > 1040 || *level < -1040)
		return -1;
	for (unsigned int k = 1; k < 64; k++) {
		int run = symbol(r, ac);
		if (run < 0)
			return -1;
		if (!run)
			break;
		k += (unsigned int)run >> 4;
		if (k > 63)
			return -1;
		fill(r);
		drop(r, run & 15);
	}
	return r->have < 0 ? -1 : 0;
}

int w2182_jpeg_check(const uint8_t *data, uint32_t n, unsigned int w, unsigned int h,
        struct w2182_jpeg_check *out) {
	struct table *t = malloc(2 * sizeof(*t));
	if (!t)
		return -ENOMEM;
	table_init(&t[0], dc_counts, dc_symbols);
	table_init(&t[1], ac_counts, ac_symbols);
	*out = (struct w2182_jpeg_check){.wanted = ((w + 15) / 16) * ((h + 15) / 16) * 6};
	struct reader r = {.data = data, .n = n};
	int level[3] = {0};
	while (out->blocks < out->wanted) {
		unsigned int in_unit = out->blocks % 6;
		if (block(&r, &t[0], &t[1], &level[in_unit < 4 ? 0 : in_unit - 3]))
			break;
		out->blocks++;
	}
	free(t);
	/* Whole bytes that were taken ahead go back, with the zero after an FF. */
	for (int spare = r.have > 0 ? r.have / 8 : 0; spare; spare--)
		r.at -= r.at >= 2 && !data[r.at - 1] && data[r.at - 2] == 0xff ? 2 : 1;
	out->end = r.at;
	for (uint32_t i = 0; i + 1 < n; i++) {
		if (data[i] != 0xff || data[i + 1] == 0xff)
			continue;
		if (!data[i + 1]) {
			out->stuffed++;
		} else if (i < out->end || out->blocks < out->wanted) {
			if (!out->markers++) {
				out->marker_at = i;
				out->marker = data[i + 1];
			}
		}
	}
	/* Damaged codes often fall into step again, but then the picture ends too early. */
	bool left_over = n - out->end > W2182_JPEG_MARGIN + 8;
	return out->blocks == out->wanted && !left_over ? 0 : -EBADMSG;
}
