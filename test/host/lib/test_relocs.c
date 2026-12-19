/* SPDX-License-Identifier: MIT */
/*
 * lib/appstore's relocation streams (lib/appstore/src/relocs.h): round trips of every type, in any
 * order, with large gaps, odd positions, empty and very large streams; damaged blocks refused; a
 * cursor resumed where it stopped; and the relocated words: moved, read back for their addend,
 * given back as the .elf had them.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "elfload/elfload.h"
#include "relocs.h"

static uint32_t rng = 0x2545F491u;

static uint32_t rnd(void) {
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static int order(const void *a, const void *b) {
	const struct rsite *x = a, *y = b;
	if (x->key != y->key)
		return x->key < y->key ? -1 : 1;
	return x->pos < y->pos ? -1 : x->pos > y->pos;
}

/* Decodes BLOCK into OUT (room for CAP): the number of sites, or -1 when damaged. */
static long decode(const uint8_t *block, size_t len, struct rsite *out, size_t cap) {
	const uint8_t *p = block, *end = block + len;
	struct rstream st;
	size_t n = 0;
	int ret;
	while ((ret = relocs_stream(&p, end, &st)) > 0) {
		struct rcursor c;
		uint32_t k = 0;
		rcursor_init(&c, &st);
		while ((ret = rcursor_next(&c)) > 0) {
			if (n == cap)
				return -1;
			out[n++] = (struct rsite){.key = st.key, .pos = c.pos, .type = c.type, .blx = c.blx};
			k++;
		}
		if (ret < 0 || k != st.count)
			return -1;
	}
	return ret < 0 ? -1 : (long)n;
}

/* Encodes N sites (shuffled first) and checks that they decode as they were: the encoded size. */
static size_t round_trip(const struct rsite *sites, size_t n) {
	struct rsite *in = malloc((n + 1) * sizeof(*in)), *want = malloc((n + 1) * sizeof(*in));
	struct rsite *got = malloc((n + 1) * sizeof(*in));
	memcpy(in, sites, n * sizeof(*in));
	memcpy(want, sites, n * sizeof(*in));
	for (size_t i = n; i > 1; i--) {
		size_t j = rnd() % i;
		struct rsite t = in[i - 1];
		in[i - 1] = in[j];
		in[j] = t;
	}
	size_t len = relocs_encode(in, n, NULL);
	uint8_t *block = malloc(len + 1);
	CHECK_INT(relocs_encode(in, n, block), len);
	qsort(want, n, sizeof(*want), order);
	long got_n = decode(block, len, got, n);
	CHECK_INT(got_n, n);
	for (size_t i = 0; got_n == (long)n && i < n; i++) {
		if (got[i].key != want[i].key || got[i].pos != want[i].pos || got[i].type != want[i].type ||
		        got[i].blx != want[i].blx) {
			fprintf(stderr, "site %zu: %u/%x/%u/%u, expected %u/%x/%u/%u\n", i, got[i].key,
			        got[i].pos, got[i].type, got[i].blx, want[i].key, want[i].pos, want[i].type,
			        want[i].blx);
			failures++;
			break;
		}
	}
	free(block);
	free(in);
	free(want);
	free(got);
	return len;
}

static void test_empty(void) {
	uint8_t b = 0xEE;
	CHECK_INT(relocs_encode(NULL, 0, &b), 0);
	CHECK_INT(b, 0xEE);
	const uint8_t *p = &b;
	struct rstream st;
	CHECK_INT(relocs_stream(&p, p, &st), 0);
	uint32_t start[3], end[3], nrel[3] = {9, 9, 9}, ncross = 9;
	relocs_layout(16, 0, 0, start, end);
	CHECK_INT(relocs_check(&b, 0, start, end, 0, nrel, &ncross), 0);
	CHECK_INT(nrel[0] + nrel[1] + nrel[2] + ncross, 0);
	/* A stream of no sites decodes too. */
	const uint8_t none[] = {5, 0, 0};
	struct rsite out[1];
	CHECK_INT(decode(none, sizeof(none), out, 1), 0);
}

static void test_every_type(void) {
	struct rsite s[4 * RT_COUNT * 2];
	size_t n = 0;
	for (unsigned t = 0; t < RT_COUNT; t++)
		for (unsigned blx = 0; blx < 2; blx++)
			for (unsigned k = 0; k < 2; k++) {
				uint32_t key = k ? RKEY_IMPORT(t) : RKEY_OWN(t % 3, (t + 1) % 3, rt_pcrel(t));
				s[n++] = (struct rsite){key, 0x40 * t + 8 * blx + 0x1000 * k, (uint8_t)t,
				        (uint8_t)blx};
				s[n++] = (struct rsite){key, 0x40 * t + 8 * blx + 0x1000 * k + 0x20000 + t,
				        (uint8_t)t, (uint8_t)blx};
			}
	round_trip(s, n);
	for (unsigned t = 0; t < RT_COUNT; t++) {
		CHECK_INT(rt_of_elf(rt_elf(t)), t);
		CHECK_INT(rt_pcrel(t), t != RT_ABS32 && t != RT_TARGET1);
	}
	CHECK_INT(rt_of_elf(0), -1);  /* R_ARM_NONE */
	CHECK_INT(rt_of_elf(40), -1); /* R_ARM_V4BX */
}

static void test_gaps(void) {
	/* From 0 to the top of the address space, gaps of every size, odd positions. */
	static const uint32_t pos[] = {0, 1, 2, 3, 4, 7, 0x80, 0x81, 0x4000, 0x4002, 0x200000,
	        0x10000001, 0x7FFFFFFC, 0x80000000, 0xFFFFFF00, 0xFFFFFFF8, 0xFFFFFFFC};
	struct rsite s[2 * sizeof(pos) / sizeof(pos[0])];
	size_t n = 0;
	for (size_t i = 0; i < sizeof(pos) / sizeof(pos[0]); i++) {
		s[n++] = (struct rsite){RKEY_IMPORT(70000), pos[i], RT_ABS32, 0};
		s[n++] = (struct rsite){RKEY_OWN(2, 0, 0), pos[i],
		        (uint8_t)(i & 1 ? RT_TARGET1 : RT_ABS32), 0};
	}
	round_trip(s, n);
	/* The same site twice (no link makes it, but it must encode as it is). */
	struct rsite twice[] = {{RKEY_OWN(2, 0, 0), 8, RT_ABS32, 0},
	        {RKEY_OWN(2, 0, 0), 12, RT_ABS32, 0}, {RKEY_OWN(2, 0, 0), 12, RT_ABS32, 0},
	        {RKEY_OWN(2, 0, 0), 16, RT_ABS32, 0}};
	round_trip(twice, 4);
	/* One site far out: a 5-byte ULEB. */
	struct rsite far = {RKEY_IMPORT(0), 0xFFFFFFFC, RT_CALL, 0};
	CHECK_INT(round_trip(&far, 1), 3 + 5);
}

static void test_bitmaps(void) {
	/* A table of pointers: one bitmap item per 33 words. */
	enum { N = 33 * 100 };
	struct rsite *s = malloc(N * sizeof(*s));
	for (uint32_t i = 0; i < N; i++)
		s[i] = (struct rsite){RKEY_OWN(2, 0, 0), 0x100 + 4 * i, RT_ABS32, 0};
	size_t len = round_trip(s, N);
	CHECK(len < N / 4);
	/* Bitmaps of every shape: sparse, holes, a type changing mid-run, the 32-bit limit. */
	for (int round = 0; round < 200; round++) {
		uint32_t p = rnd() & 0xFFFC, n = 0;
		for (uint32_t i = 0; i < N && p < 0xFFFF0000u; i++) {
			unsigned shape = rnd() % 8;
			p += shape < 5 ? 4 : shape < 7 ? 4 * (1 + rnd() % 40) : 1 + rnd() % 3;
			s[n++] = (struct rsite){RKEY_OWN(round % 3, 1, 0), p,
			        (uint8_t)(rnd() % 16 ? RT_ABS32 : RT_TARGET1), 0};
		}
		round_trip(s, n);
	}
	free(s);
}

static void test_random(void) {
	enum { N = 5000 };
	struct rsite *s = malloc(N * sizeof(*s));
	for (int round = 0; round < 100; round++) {
		size_t n = rnd() % N;
		uint32_t next[2 * 32 * 37 + 2] = {0};
		for (size_t i = 0; i < n; i++) {
			unsigned which = rnd() % 64, t = rnd() % RT_COUNT;
			uint32_t key = which < 32 ? RKEY_IMPORT(which * 37)
			                          : RKEY_OWN(which % 3, which % 4, rt_pcrel(t));
			if (which >= 32 && RKEY_PCREL(key) != rt_pcrel(t))
				t = RKEY_PCREL(key) ? RT_CALL : RT_ABS32;
			next[key] += rnd() % 4 ? 4 : 1 + rnd() % 100000;
			s[i] = (struct rsite){key, next[key], (uint8_t)t, (uint8_t)(rnd() % 8 == 0)};
		}
		round_trip(s, n);
	}
	free(s);
}

static void test_maximum(void) {
	/* One stream of a million sites, and the largest import index. */
	enum { N = 1000000 };
	struct rsite *s = malloc(N * sizeof(*s));
	for (uint32_t i = 0; i < N; i++)
		s[i] = (struct rsite){RKEY_IMPORT(0x7FFFFFFF), 8 * i + (i % 7 == 0 ? 4 : 0), RT_CALL, 0};
	round_trip(s, N);
	free(s);
}

/* An encoded block checked against a module's regions. */
static int check(struct rsite *s, size_t n, uint32_t code, uint32_t hot, uint32_t data,
        uint32_t nimports, uint32_t nrel[3], uint32_t *ncross) {
	uint8_t block[256];
	size_t len = relocs_encode(s, n, block);
	uint32_t start[3], end[3];
	relocs_layout(code, hot, data, start, end);
	return relocs_check(block, (uint32_t)len, start, end, nimports, nrel, ncross);
}

static void test_check(void) {
	uint32_t start[3], end[3], nrel[3], ncross;
	relocs_layout(10, 6, 8, start, end);
	CHECK_INT(start[1], 12);
	CHECK_INT(start[2], 20);
	CHECK_INT(end[2], 28);
	CHECK_INT(relocs_region(start, end, 6), 0);
	CHECK_INT(relocs_region(start, end, 7), -1); /* runs past the code */
	CHECK_INT(relocs_region(start, end, 12), 1);
	CHECK_INT(relocs_region(start, end, 24), 2);
	CHECK_INT(relocs_region(start, end, 25), -1);

	struct rsite ok[] = {{RKEY_OWN(0, 1, 1), 4, RT_CALL, 0}, {RKEY_OWN(2, 0, 0), 20, RT_ABS32, 0},
	        {RKEY_IMPORT(1), 12, RT_ABS32, 0}, {RKEY_IMPORT(1), 0, RT_THM_CALL, 1},
	        {RKEY_OWN(1, 3, 1), 12, RT_REL32, 0}};
	CHECK_INT(check(ok, 5, 10, 6, 8, 2, nrel, &ncross), 0);
	CHECK_INT(nrel[0], 2);
	CHECK_INT(nrel[1], 2);
	CHECK_INT(nrel[2], 1);
	CHECK_INT(ncross, 2);

	struct rsite bad[][1] = {
	        {{RKEY_IMPORT(2), 0, RT_ABS32, 0}},       /* no such import */
	        {{RKEY_OWN(0, 1, 0), 12, RT_ABS32, 0}},   /* not in its key's region */
	        {{RKEY_OWN(0, 1, 0), 0, RT_CALL, 0}},     /* PC-relative in an absolute stream */
	        {{RKEY_OWN(0, 1, 1), 0, RT_ABS32, 0}},    /* and the other way */
	        {{RKEY_OWN(0, 3, 0), 0, RT_ABS32, 0}},    /* an absolute word to an absolute address */
	        {{RKEY_OWN(2, 0, 0), 26, RT_ABS32, 0}},   /* past the stored data */
	        {{RKEY_OWN(2, 3, 1) + 2, 0, RT_ABS32, 0}} /* no such key */
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		if (check(bad[i], 1, 10, 6, 8, 2, nrel, &ncross) != -EIO) {
			fprintf(stderr, "bad block %zu accepted\n", i);
			failures++;
		}

	/* Damaged bytes: keys out of order, counts wrong, truncated, overlong, reserved bits. */
	static const struct {
		uint8_t len, b[12];
	} damaged[] = {
	        {8, {3, 1, 1, 0, 1, 1, 1, 0}},     /* key 3 then 1 */
	        {8, {3, 1, 1, 0, 3, 1, 1, 0}},     /* the same key twice */
	        {4, {3, 2, 1, 0}},                 /* two sites claimed, one there */
	        {4, {3, 1, 2, 0}},                 /* longer than the block */
	        {5, {3, 1, 2, 3, 0x40}},           /* the reserved escape bit */
	        {5, {3, 1, 2, 3, 0x1C}},           /* no such type */
	        {6, {3, 1, 3, 3, 0x80, 0}},        /* an empty bitmap */
	        {4, {3, 1, 1, 0x80}},              /* an item cut short */
	        {8, {3, 1, 5, 0x80, 0x80, 0x80, 0x80, 0x10}}, /* past 32 bits */
	        {4, {3, 1, 1, 3}},                 /* an escape without its byte */
	        {2, {3, 1}},                       /* a header cut short */
	};
	relocs_layout(1u << 30, 0, 0, start, end);
	for (size_t i = 0; i < sizeof(damaged) / sizeof(damaged[0]); i++)
		if (relocs_check(damaged[i].b, damaged[i].len, start, end, 4, nrel, &ncross) != -EIO) {
			fprintf(stderr, "damaged block %zu accepted\n", i);
			failures++;
		}
}

static void test_resume(void) {
	enum { N = 3000 };
	struct rsite *s = malloc(N * sizeof(*s));
	uint32_t p = 0;
	for (uint32_t i = 0; i < N; i++) {
		p += rnd() % 3 ? 4 : 4 + 4 * (rnd() % 50);
		s[i] = (struct rsite){RKEY_OWN(2, 0, 0), p, RT_ABS32, 0};
	}
	size_t len = relocs_encode(s, N, NULL);
	uint8_t *block = malloc(len);
	relocs_encode(s, N, block);
	const uint8_t *q = block;
	struct rstream st;
	CHECK_INT(relocs_stream(&q, block + len, &st), 1);
	/* From every item boundary, the rest of the sites as from the start. */
	struct rcursor c;
	rcursor_init(&c, &st);
	uint32_t k = 0;
	while (rcursor_next(&c) > 0) {
		if (k % 17 == 0) {
			struct rcursor r;
			rcursor_resume(&r, &st, (uint32_t)(c.item - st.items), c.item_prev);
			/* Back at the start of the current item: its sites again, then the rest. */
			uint32_t first = 0, n = 0;
			while (rcursor_next(&r) > 0) {
				if (!n)
					first = r.pos;
				n++;
			}
			CHECK(first <= c.pos);
			uint32_t j = 0;
			while (j < N && s[j].pos != first)
				j++;
			CHECK_INT(n, N - j);
		}
		k++;
	}
	CHECK_INT(k, N);
	free(block);
	free(s);
}

/* --- Relocated words ------------------------------------------------------------------------- */

static uint32_t rd32(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v) {
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> 8 * i);
}

/* Links a word of TYPE (as the .elf has it: ORIG) at P to S with addend A, then checks that the
 * addend reads back, that the .elf's word comes back, and that a move by D links as a fresh link
 * there would. */
static void word(unsigned type, uint32_t orig, bool blx, uint32_t P, uint32_t S, uint32_t V,
        int32_t A) {
	struct elfload_reloc r = {.type = (uint8_t)rt_elf(type), .thumb = S & 1, .addend = A};
	uint8_t w[4];
	wr32(w, orig);
	if (elfload_apply(&r, w, P, S, V)) {
		fprintf(stderr, "type %u: no link at %x to %x\n", type, P, S);
		failures++;
		return;
	}
	int32_t got;
	CHECK_INT(rword_addend(type, w, P, S, V, &got), 0);
	uint8_t again[4];
	memcpy(again, w, 4);
	r.addend = got;
	CHECK_INT(elfload_apply(&r, again, P, S, V), 0);
	CHECK(!memcmp(again, w, 4));
	if (got == A)
		CHECK_INT(rword_original(type, blx, rd32(w), got), orig);

	/* The target moved by 0x1000 relative to the word: as linked there afresh. */
	if (rt_pcrel(type) || type == RT_ABS32) {
		uint8_t moved[4], fresh[4];
		memcpy(moved, w, 4);
		wr32(fresh, orig);
		bool thumb;
		bool via_veneer = rword_target(type, w, P, &thumb) ==
		                  V + (uint32_t)A + (type == RT_THM_CALL ? 4u : 8u);
		int32_t d = 0x1000;
		CHECK_INT(rword_shift(type, moved, d), 0);
		if (!via_veneer && type != RT_REL32 && type != RT_ABS32) {
			r.addend = A;
			CHECK_INT(elfload_apply(&r, fresh, P, S + (uint32_t)d, 0), 0);
			CHECK(!memcmp(moved, fresh, 4));
		}
	}
}

static void test_words(void) {
	uint32_t code = 0xA1000000u, V = 0xA1080000u;
	word(RT_ABS32, 0, false, code, 0xA0123456u, V, 0);
	word(RT_ABS32, 0x10, false, code + 4, 0x9F000000u, V, 0x10);
	word(RT_TARGET1, 0, false, code, 0xA0001001u, V, 0);
	word(RT_REL32, 0, false, code + 0x20, 0x9F800000u, V, 0);
	word(RT_REL32, 0x8, false, code + 0x20, 0xA1004000u, V, 8);
	/* ARM calls: direct, to Thumb (BLX), out of reach (the veneer), conditional B. */
	word(RT_CALL, 0xEBFFFFFEu, false, code + 0x100, code + 0x40000, V, -8);
	word(RT_CALL, 0xEBFFFFFEu, false, code + 0x100, code + 0x40001, V, -8);
	word(RT_CALL, 0xFAFFFFFEu, true, code + 0x100, code + 0x40000, V, -8);
	word(RT_CALL, 0xEBFFFFFEu, false, code + 0x100, 0xA0010000u, V, -8);
	word(RT_JUMP24, 0xEAFFFFFEu, false, code + 0x100, code - 0x30000, V, -8);
	word(RT_JUMP24, 0x0AFFFFFEu, false, code + 0x100, 0xA0010000u, V, -8);
	word(RT_JUMP24, 0xEAFFFFFEu, false, code + 0x100, code + 0x40001, V, -8);
	word(RT_PC24, 0x1BFFFFFEu, false, code + 0x100, code + 0x2000, V, -8);
	/* Thumb calls: to Thumb, to ARM (BLX), out of reach, at a halfword. */
	word(RT_THM_CALL, 0xFFFEF7FFu, false, code + 0x102, code + 0x30001, V, -4);
	word(RT_THM_CALL, 0xEFFEF7FFu, true, code + 0x102, code + 0x30000, V, -4);
	word(RT_THM_CALL, 0xFFFEF7FFu, false, code + 0x100, code + 0x30000, V, -4);
	word(RT_THM_CALL, 0xFFFEF7FFu, false, code + 0x102, 0xA0010001u, V, -4);
	word(RT_THM_CALL, 0xFFFEF7FFu, false, code + 0x102, 0xA0010000u, V, -4);

	/* Out of reach after a move; a branch moved by a part of a word. */
	uint8_t w[4];
	wr32(w, 0xEB7FFFFFu);
	CHECK_INT(rword_shift(RT_CALL, w, 4), -ERANGE);
	wr32(w, 0xEB000000u);
	CHECK_INT(rword_shift(RT_CALL, w, 2), -ERANGE);
	wr32(w, 0xF800F3FFu);
	CHECK_INT(rword_shift(RT_THM_CALL, w, 0x400000), -ERANGE);
	/* A word that isn't what its relocation makes. */
	int32_t A;
	wr32(w, 0xE1A00000u);
	CHECK_INT(rword_addend(RT_THM_CALL, w, code, 0xA0010001u, V, &A), -EIO);

	/* The local symbols of a re-emitted branch: target and canonical addend link it back. */
	static const struct {
		unsigned type;
		uint32_t orig, S;
	} cross[] = {{RT_CALL, 0xEBFFFFFEu, 0x9F800010u}, {RT_CALL, 0xEBFFFFFEu, 0x9F800011u},
	        {RT_JUMP24, 0xEAFFFFFEu, 0x9F800010u}, {RT_THM_CALL, 0xF800F000u, 0x9F800021u},
	        {RT_THM_CALL, 0xF800F000u, 0x9F800020u}, {RT_REL32, 0, 0x9F800000u}};
	for (size_t i = 0; i < sizeof(cross) / sizeof(cross[0]); i++) {
		unsigned t = cross[i].type;
		uint32_t P = 0x9F7FF002u & (t == RT_THM_CALL ? ~1u : ~3u);
		struct elfload_reloc r = {.type = (uint8_t)rt_elf(t), .thumb = cross[i].S & 1,
		        .addend = rword_canonical(t)};
		uint8_t linked[4], back[4];
		wr32(linked, cross[i].orig);
		CHECK_INT(elfload_apply(&r, linked, P, cross[i].S, 0), 0);
		bool thumb;
		uint32_t T = rword_target(t, linked, P, &thumb);
		CHECK_INT(T, cross[i].S);
		bool blx = t == RT_THM_CALL ? !thumb : thumb;
		wr32(back, rword_original(t, blx, rd32(linked), rword_canonical(t)));
		r.thumb = thumb;
		CHECK_INT(elfload_apply(&r, back, P, T, 0), 0);
		CHECK(!memcmp(back, linked, 4));
	}
}

int main(void) {
	test_empty();
	test_every_type();
	test_gaps();
	test_bitmaps();
	test_random();
	test_maximum();
	test_check();
	test_resume();
	test_words();
	return check_result("test_relocs");
}
