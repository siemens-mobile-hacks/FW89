/* SPDX-License-Identifier: MIT */
/*
 * A C model of FW89's DSP FLAC decoder (dsp/flac/flac.asm), the frame decoder of the host
 * tests' "flac-dsp" backend (audiod/flac_dsp.h). It follows the DSP's arithmetic, not dr_flac's:
 * the frame as big-endian 16-bit words, the first channel kept as its low 16 bits only, the
 * prediction as a sum of 16 x 16-bit products (the side channel's 17-bit samples split into a
 * signed low half and a high part), and it refuses what the DSP refuses. The backend's output
 * still has to be dr_flac's, bit for bit.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/flac_dsp.h"
#include "flacmodel.h"

#define MAX_ORDER 32

struct bits {
	const uint16_t *w;
	uint32_t pos; /* in bits */
	uint32_t end; /* in bits */
};

/* n <= 16 bits, as the DSP reads them: two words, the consumed bits masked off. */
static uint32_t get(struct bits *b, unsigned n) {
	uint32_t i = b->pos >> 4, bit = b->pos & 15;

	if (b->pos + n > b->end) {
		b->pos = b->end + 1;
		return 0;
	}
	uint32_t win = ((uint32_t)(b->w[i] & (0xFFFFu >> bit)) << 16) | b->w[i + 1];
	b->pos += n;
	return n ? win >> (32 - bit - n) : 0;
}

static uint32_t get_wide(struct bits *b, unsigned n) {
	if (n <= 16)
		return get(b, n);
	uint32_t hi = get(b, n - 16);
	return hi << 16 | get(b, 16);
}

static int32_t get_signed(struct bits *b, unsigned n) {
	uint32_t v = get_wide(b, n);
	return n ? (int32_t)(v << (32 - n)) >> (32 - n) : 0;
}

/* Leading zeros up to the next 1; false past the end. */
static bool unary(struct bits *b, uint32_t *q) {
	*q = 0;
	for (;;) {
		if (b->pos >= b->end)
			return false;
		uint32_t i = b->pos >> 4, bit = b->pos & 15;
		uint32_t win = ((uint32_t)(b->w[i] & (0xFFFFu >> bit)) << 16) | b->w[i + 1];
		if (win) {
			unsigned z = (unsigned)__builtin_clz(win) - bit;
			*q += z;
			b->pos += z + 1;
			return true;
		}
		*q += 32 - bit;
		b->pos += 32 - bit;
	}
}

struct sub {
	int16_t lo[DEC_FLAC_DSP_MAX_BLOCK]; /* low half, signed */
	int16_t hi[DEC_FLAC_DSP_MAX_BLOCK]; /* (s - lo) >> 16 */
};

static int32_t value(const struct sub *s, uint32_t i) {
	return (int32_t)((uint32_t)s->hi[i] << 16) + s->lo[i];
}

static void put(struct sub *s, uint32_t i, int32_t v) {
	s->lo[i] = (int16_t)v;
	s->hi[i] = (int16_t)((v - s->lo[i]) >> 16);
}

/* One subframe into s; false when the DSP would refuse it. */
static bool subframe(struct bits *b, unsigned bps, uint32_t block, struct sub *s) {
	static const int16_t fixed[5][4] = {{0}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
	int16_t coef[MAX_ORDER];
	unsigned order, shift = 0, wasted = 0;

	if (get(b, 1))
		return false;
	unsigned type = get(b, 6);
	if (get(b, 1)) {
		uint32_t q;
		if (!unary(b, &q))
			return false;
		wasted = q + 1;
		if (wasted >= bps)
			return false;
		bps -= wasted;
	}
	if (type == 0) {
		int32_t v = get_signed(b, bps);
		for (uint32_t i = 0; i < block; i++)
			put(s, i, v);
		return b->pos <= b->end;
	}
	if (type == 1) {
		for (uint32_t i = 0; i < block; i++)
			put(s, i, get_signed(b, bps));
		return b->pos <= b->end;
	}
	if (type >= 8 && type <= 12) {
		order = type - 8;
		for (unsigned i = 0; i < order; i++)
			coef[i] = fixed[order][i];
	} else if (type >= 32) {
		order = type - 31;
	} else {
		return false;
	}
	if (order > block)
		return false;
	for (unsigned i = 0; i < order; i++)
		put(s, i, get_signed(b, bps));
	if (type >= 32) {
		unsigned prec = get(b, 4) + 1;
		int32_t sh = get_signed(b, 5);
		if (prec == 16 || sh < 0)
			return false;
		shift = (unsigned)sh;
		for (unsigned i = 0; i < order; i++)
			coef[i] = (int16_t)get_signed(b, prec);
	}
	unsigned method = get(b, 2);
	if (method > 1)
		return false;
	unsigned po = get(b, 4), kbits = method ? 5 : 4, esc = method ? 31 : 15;
	uint32_t per = block >> po;
	if ((per << po) != block || per < order)
		return false;
	uint32_t n = order;
	for (uint32_t part = 0; part < (1u << po); part++) {
		uint32_t count = part ? per : per - order;
		unsigned k = get(b, kbits);
		unsigned raw = 0;
		if (k == esc)
			raw = get(b, 5);
		for (uint32_t j = 0; j < count; j++, n++) {
			int32_t res;
			if (k == esc) {
				res = get_signed(b, raw);
			} else {
				uint32_t q;
				if (!unary(b, &q))
					return false;
				uint32_t u = (q << k) | get_wide(b, k);
				res = (int32_t)(u >> 1) ^ -(int32_t)(u & 1);
			}
			/* The DSP's 36-bit accumulator: the sum of the high parts' products, << 16, then
			 * the low halves'. A valid stream's sum fits, so int64 stands for it. */
			int64_t hi = 0, lo = 0;
			for (unsigned t = 0; t < order; t++) {
				hi += (int32_t)coef[t] * s->hi[n - 1 - t];
				lo += (int32_t)coef[t] * s->lo[n - 1 - t];
			}
			int64_t acc = hi * 65536 + lo;
			put(s, n, (int32_t)((acc >> shift) + res));
		}
		if (b->pos > b->end)
			return false;
	}
	if (wasted)
		for (uint32_t i = 0; i < block; i++)
			put(s, i, (int32_t)((uint32_t)value(s, i) << wasted));
	return true;
}

static int64_t shl(int64_t x, unsigned n) {
	return (int64_t)((uint64_t)x << n);
}

static int16_t out16(int64_t x) {
	return (int16_t)(uint16_t)((uint64_t)x >> 16);
}

long flacmodel_frame(void *ctx, const struct dec_flac_frame *f, int16_t *pcm) {
	struct flacmodel *m = ctx;
	uint32_t words = (f->len + 1) / 2 + 2;
	uint16_t *w = calloc(words, sizeof(*w));
	struct sub *s0 = malloc(sizeof(*s0)), *s1 = malloc(sizeof(*s1));
	long ret = DEC_ERR_UNSUPPORTED;

	if (!w || !s0 || !s1)
		goto out;
	for (uint32_t i = 0; i < f->len; i++)
		w[i / 2] = (uint16_t)(w[i / 2] | f->data[i] << (i & 1 ? 0 : 8));
	struct bits b = {w, f->header_len * 8u, (f->len - 2) * 8u};
	unsigned a = f->assignment, bps = f->bps, block = f->blocksize;
	unsigned unused = 32 - bps;
	m->frames++;
	if (m->refuse_every && m->frames % m->refuse_every == 0)
		goto out;
	if (!subframe(&b, bps + (a == 9), block, s0))
		goto out;
	/* The DSP keeps only the first channel's low half. */
	memset(s0->hi, 0, sizeof(s0->hi));
	if (f->channels == 1) {
		for (unsigned i = 0; i < block; i++)
			pcm[i] = out16(shl(value(s0, i), unused));
		ret = block;
		goto out;
	}
	if (!subframe(&b, bps + (a == 8 || a == 10), block, s1))
		goto out;
	for (unsigned i = 0; i < block; i++) {
		int64_t c0 = s0->lo[i], c1 = value(s1, i), l, r;
		switch (a) {
			case 8:
				l = shl(c0, unused);
				r = l - shl(c1, unused);
				break;
			case 9:
				r = shl(c1, unused);
				l = shl(c0, unused) + r;
				break;
			case 10: {
				int64_t mid = c0 * 2 + (c1 & 1);
				l = shl(mid + c1, unused - 1);
				r = shl(mid - c1, unused - 1);
				break;
			}
			default:
				l = shl(c0, unused);
				r = shl(c1, unused);
				break;
		}
		pcm[2 * i] = out16(l);
		pcm[2 * i + 1] = out16(r);
	}
	ret = block;
out:
	free(w);
	free(s0);
	free(s1);
	return ret;
}
