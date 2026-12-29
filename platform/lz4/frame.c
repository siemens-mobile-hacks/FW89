// SPDX-License-Identifier: MIT
#include <platform/lz4_frame.h>
#include <lz4.h>
#include <stdlib.h>
#include <string.h>

// Magic, FLG, BD, and the corresponding XXH32 header checksum byte.
// The Android client uses the default linked-block profile. We emit independent
// blocks so the encoder needs only a small input buffer and the BSP hash table.
static const uint8_t linked[] = {4, 0x22, 0x4d, 0x18, 0x40, 0x40, 0xc0};
static const uint8_t independent[] = {4, 0x22, 0x4d, 0x18, 0x60, 0x40, 0x82};
#define RAW    0x80000000u
#define WINDOW 65536u

struct encoder {
	uint16_t positions[LZ4_POSITION_COUNT];
	uint8_t raw[4096], packed[4 + 4096];
};

bool lz4_frame_encode(struct lz4_io io) {
	struct encoder *e = malloc(sizeof *e);
	if (!e)
		return false;
	bool ok = io.write(io.ctx, independent, sizeof independent);
	while (ok) {
		int n = io.read(io.ctx, e->raw, sizeof e->raw);
		if (n <= 0) {
			uint32_t end = 0;
			ok = n == 0 && io.write(io.ctx, &end, sizeof end);
			break;
		}
		uint32_t size = lz4_compress(e->positions, e->raw, n, e->packed + 4, n - 1);
		uint32_t header = size ? size : RAW | (unsigned)n;
		memcpy(e->packed, &header, sizeof header);
		if (!size)
			memcpy(e->packed + 4, e->raw, n);
		ok = io.write(io.ctx, e->packed, 4 + (header & ~RAW));
	}
	free(e);
	return ok;
}

struct decoder {
	struct lz4_io io;
	unsigned pos, size, left, start;
	uint8_t input[2048];
	uint8_t history[WINDOW];
};

// File-sync DATA boundaries need not coincide with LZ4 block boundaries.
static bool take(struct decoder *d, void *dst, unsigned n) {
	uint8_t *out = dst;
	if (n > d->left)
		return false;
	d->left -= n;
	while (n) {
		if (d->pos == d->size) {
			int k = d->io.read(d->io.ctx, d->input, sizeof d->input);
			if (k <= 0)
				return false;
			d->pos = 0;
			d->size = k;
		}
		unsigned k = d->size - d->pos;
		if (k > n)
			k = n;
		memcpy(out, d->input + d->pos, k);
		d->pos += k;
		out += k;
		n -= k;
	}
	return true;
}
static bool length(struct decoder *d, unsigned *n) {
	if (*n < 15)
		return true;
	uint8_t extra;
	do {
		if (!take(d, &extra, 1) || *n > WINDOW - extra)
			return false;
		*n += extra;
	} while (extra == 255);
	return true;
}

static bool read_literals(struct decoder *d, unsigned pos, unsigned n) {
	pos = (d->start + pos) & (WINDOW - 1);
	unsigned first = n < WINDOW - pos ? n : WINDOW - pos;
	return take(d, d->history + pos, first) && take(d, d->history, n - first);
}

// The previous block ends immediately before history[start] in the circular
// dictionary. Each byte written replaces the oldest byte no match can reach.
static unsigned block(struct decoder *d, unsigned previous) {
	unsigned used = 0;
	while (d->left) {
		uint8_t token;
		if (!take(d, &token, 1))
			return 0;
		unsigned literals = token >> 4;
		if (!length(d, &literals) || literals > WINDOW - used || !read_literals(d, used, literals))
			return 0;
		used += literals;
		if (!d->left)
			return used;
		uint16_t offset;
		unsigned match = token & 15;
		if (!take(d, &offset, 2) || !offset || offset > previous + used || !length(d, &match) ||
		        match + 4 > WINDOW - used)
			return 0;
		match += 4;
		while (match--) {
			unsigned pos = d->start + used;
			d->history[pos & (WINDOW - 1)] = d->history[(pos - offset) & (WINDOW - 1)];
			used++;
		}
	}
	return 0;
}

static bool decode(struct decoder *d) {
	uint8_t header[sizeof linked];
	d->left = sizeof header;
	if (!take(d, header, sizeof header))
		return false;
	bool chained = !memcmp(header, linked, sizeof linked);
	if (!chained && memcmp(header, independent, sizeof independent))
		return false;
	unsigned previous = 0;
	for (;;) {
		uint32_t h;
		d->left = sizeof h;
		if (!take(d, &h, sizeof h))
			return false;
		if (!h)
			return d->pos == d->size && d->io.read(d->io.ctx, d->input, 1) == 0;
		d->left = h & ~RAW;
		if (!d->left || d->left > WINDOW)
			return false;
		unsigned n = d->left;
		if (h & RAW) {
			if (!read_literals(d, 0, n))
				return false;
		} else {
			n = block(d, previous);
			if (!n)
				return false;
		}
		unsigned first = n < WINDOW - d->start ? n : WINDOW - d->start;
		if (!d->io.write(d->io.ctx, d->history + d->start, first) ||
		        (n > first && !d->io.write(d->io.ctx, d->history, n - first)))
			return false;
		if (chained) {
			d->start = (d->start + n) & (WINDOW - 1);
			previous = previous + n < WINDOW ? previous + n : WINDOW;
		}
	}
}
bool lz4_frame_decode(struct lz4_io io) {
	struct decoder *d = calloc(1, sizeof *d);
	if (!d)
		return false;
	d->io = io;
	bool ok = decode(d);
	free(d);
	return ok;
}
