/* SPDX-License-Identifier: MIT */
/* A record's relocation streams (relocs.h). ELF for the ARM Architecture (AAELF) names the
 * relocations. */
#include "relocs.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "elfload/elfload.h"

enum { R_ARM_PC24 = 1, R_ARM_ABS32 = 2, R_ARM_REL32 = 3, R_ARM_THM_CALL = 10, R_ARM_CALL = 28,
	R_ARM_JUMP24 = 29, R_ARM_TARGET1 = 38 };

static const uint8_t elf_type[RT_COUNT] = {R_ARM_ABS32, R_ARM_CALL, R_ARM_JUMP24, R_ARM_TARGET1,
        R_ARM_REL32, R_ARM_PC24, R_ARM_THM_CALL};

#define ESC_BLX    0x20u
#define ESC_ZERO   0x40u
#define ESC_BITMAP 0x80u
#define BITMAP_MAX 32u

int rt_of_elf(unsigned r_arm) {
	for (unsigned t = 0; t < RT_COUNT; t++)
		if (elf_type[t] == r_arm)
			return (int)t;
	return -1;
}

unsigned rt_elf(unsigned type) {
	return type < RT_COUNT ? elf_type[type] : 0;
}

bool rt_pcrel(unsigned type) {
	return type != RT_ABS32 && type != RT_TARGET1;
}

static uint32_t rd32(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t rd16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static void wr16(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v) {
	wr16(p, v);
	wr16(p + 2, v >> 16);
}

/* --- Encoding --------------------------------------------------------------------------------- */

static unsigned uleb_len(uint32_t v) {
	unsigned n = 1;
	while (v >= 0x80) {
		v >>= 7;
		n++;
	}
	return n;
}

static uint32_t put_uleb(uint8_t *out, uint32_t o, uint32_t v) {
	do {
		uint8_t b = v & 0x7F;
		v >>= 7;
		if (out)
			out[o] = (uint8_t)(b | (v ? 0x80 : 0));
		o++;
	} while (v);
	return o;
}

static int site_order(const void *a, const void *b) {
	const struct rsite *x = a, *y = b;
	if (x->key != y->key)
		return x->key < y->key ? -1 : 1;
	if (x->pos != y->pos)
		return x->pos < y->pos ? -1 : 1;
	return (x->type << 1 | x->blx) - (y->type << 1 | y->blx);
}

static bool inline_type(const struct rsite *s, uint32_t gap) {
	return s->type <= RT_JUMP24 && !s->blx && !(gap & 3);
}

/* One site as an item of its own, GAP bytes after the previous. */
static unsigned single_cost(const struct rsite *s, uint32_t gap) {
	return inline_type(s, gap) ? uleb_len(gap >> 2 << 2) : uleb_len(gap >> 2 << 2 | 3) + 1;
}

/* A stream's items: greedy, a bitmap item where it takes fewer bytes than the sites alone. */
static uint32_t items(const struct rsite *s, size_t n, uint8_t *out) {
	uint32_t o = 0, prev = 0;
	for (size_t i = 0; i < n;) {
		uint32_t gap = s[i].pos - prev;
		unsigned alone = single_cost(&s[i], gap), covered = 0;
		size_t best = i + 1;
		uint32_t bm = 0, best_bm = 0;
		long best_saving = 0;
		for (size_t j = i + 1; j < n; j++) {
			uint32_t d = s[j].pos - s[i].pos;
			if (s[j].pos == s[j - 1].pos || d & 3 || d / 4 > BITMAP_MAX || s[j].type != s[i].type ||
			        s[j].blx != s[i].blx)
				break;
			bm |= 1u << (d / 4 - 1);
			covered += single_cost(&s[j], s[j].pos - s[j - 1].pos);
			long saving = (long)(alone + covered) -
			              (long)(uleb_len(gap >> 2 << 2 | 3) + 1 + uleb_len(bm));
			if (saving > best_saving) {
				best_saving = saving;
				best = j + 1;
				best_bm = bm;
			}
		}
		if (best > i + 1 || !inline_type(&s[i], gap)) {
			o = put_uleb(out, o, gap >> 2 << 2 | 3);
			if (out)
				out[o] = (uint8_t)((gap & 3) | s[i].type << 2 | (s[i].blx ? ESC_BLX : 0) |
				                   (best > i + 1 ? ESC_BITMAP : 0));
			o++;
			if (best > i + 1)
				o = put_uleb(out, o, best_bm);
		} else {
			o = put_uleb(out, o, gap >> 2 << 2 | s[i].type);
		}
		prev = s[best - 1].pos;
		i = best;
	}
	return o;
}

size_t relocs_encode(struct rsite *s, size_t n, uint8_t *out) {
	if (n)
		qsort(s, n, sizeof(*s), site_order);
	uint32_t o = 0;
	for (size_t i = 0; i < n;) {
		size_t j = i;
		while (j < n && s[j].key == s[i].key)
			j++;
		uint32_t len = items(s + i, j - i, NULL);
		o = put_uleb(out, o, s[i].key);
		o = put_uleb(out, o, (uint32_t)(j - i));
		o = put_uleb(out, o, len);
		if (out)
			items(s + i, j - i, out + o);
		o += len;
		i = j;
	}
	return o;
}

/* --- Decoding --------------------------------------------------------------------------------- */

static int get_uleb(const uint8_t **p, const uint8_t *end, uint32_t *v) {
	uint32_t r = 0;
	for (unsigned shift = 0; shift < 35; shift += 7) {
		if (*p >= end)
			return -EIO;
		uint8_t b = *(*p)++;
		if (shift == 28 && (b & 0x70))
			return -EIO;
		r |= (uint32_t)(b & 0x7F) << shift;
		if (!(b & 0x80)) {
			*v = r;
			return 0;
		}
	}
	return -EIO;
}

int relocs_stream(const uint8_t **p, const uint8_t *end, struct rstream *st) {
	if (*p == end)
		return 0;
	if (get_uleb(p, end, &st->key) || get_uleb(p, end, &st->count) ||
	        get_uleb(p, end, &st->len) || st->len > (size_t)(end - *p))
		return -EIO;
	st->items = *p;
	*p += st->len;
	return 1;
}

void rcursor_init(struct rcursor *c, const struct rstream *st) {
	memset(c, 0, sizeof(*c));
	c->p = st->items;
	c->end = st->items + st->len;
	c->item = c->p;
}

void rcursor_resume(struct rcursor *c, const struct rstream *st, uint32_t item_off, uint32_t prev) {
	rcursor_init(c, st);
	c->p = c->item = st->items + (item_off <= st->len ? item_off : st->len);
	c->pos = c->item_prev = prev;
}

int rcursor_next(struct rcursor *c) {
	if (c->bits) {
		unsigned i = 0;
		while (!(c->bits >> i & 1))
			i++;
		c->bits &= c->bits - 1;
		c->pos = c->base + 4 * (i + 1);
		return 1;
	}
	if (c->p == c->end)
		return 0;
	c->item = c->p;
	c->item_prev = c->pos;
	uint32_t v;
	if (get_uleb(&c->p, c->end, &v))
		return -EIO;
	uint32_t gap = v >> 2 << 2;
	c->blx = 0;
	if ((v & 3) != 3) {
		c->type = (uint8_t)(v & 3);
	} else {
		if (c->p == c->end)
			return -EIO;
		uint8_t e = *c->p++;
		c->type = (uint8_t)(e >> 2 & 7);
		c->blx = !!(e & ESC_BLX);
		if (e & ESC_ZERO || c->type >= RT_COUNT)
			return -EIO;
		gap += e & 3;
		if (e & ESC_BITMAP) {
			if (get_uleb(&c->p, c->end, &c->bits) || !c->bits)
				return -EIO;
		}
	}
	if (c->pos + gap < c->pos || (c->bits && c->pos + gap > UINT32_MAX - 4 * (BITMAP_MAX + 1)))
		return -EIO;
	c->pos += gap;
	c->base = c->pos;
	return 1;
}

void relocs_layout(uint32_t code_size, uint32_t hot_size, uint32_t data_init, uint32_t start[3],
        uint32_t end[3]) {
	start[0] = 0;
	end[0] = code_size;
	start[1] = (code_size + 3) & ~3u;
	end[1] = start[1] + hot_size;
	start[2] = start[1] + ((hot_size + 3) & ~3u);
	end[2] = start[2] + data_init;
}

int relocs_region(const uint32_t start[3], const uint32_t end[3], uint32_t pos) {
	for (int r = 2; r >= 0; r--)
		if (pos >= start[r] && pos < end[r] && end[r] - pos >= 4)
			return r;
	return -1;
}

int relocs_check(const uint8_t *block, uint32_t len, const uint32_t start[3], const uint32_t end[3],
        uint32_t nimports, uint32_t nrel[3], uint32_t *ncross) {
	const uint8_t *p = block, *stop = block + len;
	struct rstream st;
	uint32_t last = 0;
	bool first = true;
	int ret;
	memset(nrel, 0, 3 * sizeof(nrel[0]));
	*ncross = 0;
	while ((ret = relocs_stream(&p, stop, &st)) > 0) {
		if ((!first && st.key <= last) || (!RKEY_IS_IMPORT(st.key) && st.key > RKEY_OWN_MAX))
			return -EIO;
		first = false;
		last = st.key;
		bool imp = RKEY_IS_IMPORT(st.key), pcrel = !imp && RKEY_PCREL(st.key);
		unsigned src = RKEY_SRC(st.key), tgt = RKEY_TGT(st.key);
		if (imp ? RKEY_K(st.key) >= nimports : src > 2 || (!pcrel && tgt == RTGT_ABSOLUTE))
			return -EIO;
		struct rcursor c;
		rcursor_init(&c, &st);
		uint32_t n = 0;
		while ((ret = rcursor_next(&c)) > 0) {
			int r = relocs_region(start, end, c.pos);
			if (r < 0 || (!imp && ((unsigned)r != src || rt_pcrel(c.type) != pcrel)))
				return -EIO;
			n++;
			nrel[r]++;
			*ncross += pcrel;
		}
		if (ret < 0 || n != st.count)
			return -EIO;
	}
	return ret;
}

/* --- Relocated words -------------------------------------------------------------------------- */

static int32_t sign_extend(uint32_t v, unsigned bits) {
	uint32_t m = 1u << (bits - 1);
	return (int32_t)((v ^ m) - m);
}

static bool fits(int64_t v, unsigned bits) {
	return v >= -((int64_t)1 << (bits - 1)) && v < ((int64_t)1 << (bits - 1));
}

static bool arm_blx(uint32_t insn) {
	return (insn >> 25) == 0x7D;
}

static int32_t arm_disp(uint32_t insn) {
	return sign_extend(insn & 0xFFFFFF, 24) * 4 | (arm_blx(insn) ? (int32_t)(insn >> 23 & 2) : 0);
}

static bool thumb_to_arm(const uint8_t *w) {
	return (rd16(w + 2) & 0xF800) == 0xE800;
}

static int32_t thumb_disp(const uint8_t *w) {
	uint32_t hi = rd16(w) & 0x7FFu, lo = rd16(w + 2) & 0x7FFu;
	return sign_extend(hi << 12 | lo << 1, 23);
}

int rword_shift(unsigned type, uint8_t *w, int32_t d) {
	uint32_t x = rd32(w);
	switch (type) {
	case RT_ABS32:
	case RT_TARGET1:
	case RT_REL32:
		wr32(w, x + (uint32_t)d);
		return 0;
	case RT_PC24:
	case RT_CALL:
	case RT_JUMP24: {
		int64_t v = (int64_t)arm_disp(x) + d;
		if (!fits(v, 26) || d & 3)
			return -ERANGE;
		if (arm_blx(x))
			x = 0xFA000000u | ((uint32_t)v & 2) << 23 | ((uint32_t)v >> 2 & 0xFFFFFF);
		else
			x = (x & 0xFF000000u) | ((uint32_t)v >> 2 & 0xFFFFFF);
		wr32(w, x);
		return 0;
	}
	case RT_THM_CALL: {
		int64_t v = (int64_t)thumb_disp(w) + d;
		if (!fits(v, 23) || d & 3)
			return -ERANGE;
		wr16(w, 0xF000u | ((uint32_t)v >> 12 & 0x7FF));
		wr16(w + 2, (rd16(w + 2) & 0xF800u) | ((uint32_t)v >> 1 & 0x7FF));
		return 0;
	}
	default:
		return -ERANGE;
	}
}

int rword_addend(unsigned type, const uint8_t *where, uint32_t P, uint32_t S, uint32_t V,
        int32_t *addend) {
	uint32_t x = rd32(where), cand[2];
	unsigned n = 0;
	switch (type) {
	case RT_ABS32:
	case RT_TARGET1:
		cand[n++] = x - S;
		break;
	case RT_REL32:
		cand[n++] = x - S + P;
		break;
	case RT_PC24:
	case RT_CALL:
	case RT_JUMP24: {
		uint32_t T = P + (uint32_t)arm_disp(x);
		cand[n++] = T - (S & ~1u);
		cand[n++] = T - V;
		break;
	}
	case RT_THM_CALL: {
		bool to_arm = thumb_to_arm(where);
		uint32_t T = (to_arm ? P & ~3u : P) + (uint32_t)thumb_disp(where);
		cand[n++] = T - (S & ~1u);
		if (to_arm)
			cand[n++] = T - V;
		break;
	}
	default:
		return -EIO;
	}
	/* The compiler's addend is small (-8 for a call): the direct reading first. */
	if (n == 2 && labs((long)(int32_t)cand[1]) < labs((long)(int32_t)cand[0])) {
		uint32_t t = cand[0];
		cand[0] = cand[1];
		cand[1] = t;
	}
	for (unsigned i = 0; i < n; i++) {
		struct elfload_reloc r = {.type = (uint8_t)rt_elf(type), .thumb = S & 1,
		        .addend = (int32_t)cand[i]};
		uint8_t tmp[4];
		memcpy(tmp, where, 4);
		if (!elfload_apply(&r, tmp, P, S, V) && !memcmp(tmp, where, 4)) {
			*addend = (int32_t)cand[i];
			return 0;
		}
	}
	return -EIO;
}

int32_t rword_canonical(unsigned type) {
	return type == RT_THM_CALL ? -4 : type == RT_REL32 || !rt_pcrel(type) ? 0 : -8;
}

uint32_t rword_target(unsigned type, const uint8_t *where, uint32_t P, bool *thumb) {
	uint32_t x = rd32(where);
	*thumb = false;
	switch (type) {
	case RT_PC24:
	case RT_CALL:
	case RT_JUMP24:
		*thumb = arm_blx(x);
		return (P + (uint32_t)arm_disp(x) + 8) | *thumb;
	case RT_THM_CALL: {
		bool to_arm = thumb_to_arm(where);
		*thumb = !to_arm;
		return ((to_arm ? P & ~3u : P) + (uint32_t)thumb_disp(where) + 4) | *thumb;
	}
	case RT_REL32:
		return x + P;
	default:
		return x;
	}
}

uint32_t rword_original(unsigned type, bool blx, uint32_t word, int32_t addend) {
	uint32_t A = (uint32_t)addend;
	switch (type) {
	case RT_ABS32:
	case RT_TARGET1:
	case RT_REL32:
		return A;
	case RT_PC24:
	case RT_CALL:
	case RT_JUMP24:
		if (blx || (A & 2))
			return 0xFA000000u | (A & 2) << 23 | (A >> 2 & 0xFFFFFF);
		if (arm_blx(word))
			word = 0xEB000000u;
		return (word & 0xFF000000u) | (A >> 2 & 0xFFFFFF);
	case RT_THM_CALL:
		return (0xF000u | (A >> 12 & 0x7FF)) | ((blx ? 0xE800u : 0xF800u) | (A >> 1 & 0x7FF)) << 16;
	default:
		return word;
	}
}
