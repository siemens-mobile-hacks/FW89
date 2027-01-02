/* SPDX-License-Identifier: MIT */
/*
 * The packages again (appstore/appstore.h, D111): a record rebuilt into a relocatable .elf, and a
 * bundle into a .pkg89 (a zip of stored members), any range of either made when it is read.
 *
 * The .elf has one section per region (.text without the veneers, .fw89.hot, .data and .bss) and
 * one relocation section for each, with a relocation for every site the record keeps (relocs.h),
 * in stream order. A word aimed at the module's own region is relocated against that region's
 * section and holds its offset there; a PC-relative one between regions against a local symbol at
 * its target, with the usual addend (-8 for an ARM call); an import's against the import, its
 * word holding the addend it was linked with. What the record doesn't keep (branches inside a
 * region) stays as linked: it holds wherever the region goes. Symbols: the null one, the three
 * regions' sections, the branch targets, then the globals (the exports, the entry when it isn't
 * one, the imports). ELF for the ARM Architecture (AAELF) names the relocations.
 */
#include "appstore/appstore.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "record.h"
#include "relocs.h"

/* The .elf's sections, in file order; SEC_SHDR is the section header table. */
enum { SEC_TEXT = 1, SEC_HOT, SEC_DATA, SEC_BSS, SEC_REL_TEXT, SEC_REL_HOT, SEC_REL_DATA,
	SEC_SYMTAB, SEC_STRTAB, SEC_MANIFEST, SEC_IMPORTS, SEC_EXPORTS, SEC_SHSTRTAB, SEC_COUNT };

#define EHDR_SIZE    52u
#define SHDR_SIZE    40u
#define SYM_SIZE     16u
#define SHN_ABS      0xFFF1u
#define SYM_SECTIONS 4u /* the null symbol, then one per region's section */

static const char shstrtab[] = "\0.text\0.fw89.hot\0.data\0.bss\0.rel.text\0.rel.fw89.hot\0"
                               ".rel.data\0.symtab\0.strtab\0.fw89.manifest\0.fw89.imports\0"
                               ".fw89.exports\0.shstrtab";
/* Each section's name in shstrtab. */
static const uint16_t sec_name[SEC_COUNT] = {0, 1, 7, 17, 23, 28, 38, 52, 62, 70, 78, 93, 107, 121};

static uint32_t up4(uint32_t v) {
	return (v + 3) & ~3u;
}

static void wr16(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v) {
	wr16(p, v);
	wr16(p + 2, v >> 16);
}

static uint32_t rd32(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static const uint8_t *at(const struct appstore *s, uint32_t addr) {
	return s->f.map(s->f.ctx, addr);
}

static const struct hdr *hdr(const struct appstore *s, uint32_t addr) {
	return (const struct hdr *)(const void *)at(s, addr + HDR_OFF);
}

/* Copies what of the piece [POFF, POFF + PLEN) of the file lies in [OFF, OFF + LEN) to BUF. */
static void piece(uint32_t off, uint32_t len, uint8_t *buf, uint32_t poff, const void *src,
        uint32_t plen) {
	uint32_t a = poff > off ? poff : off, b = poff + plen < off + len ? poff + plen : off + len;
	if (a < b)
		memcpy(buf + (a - off), (const uint8_t *)src + (a - poff), b - a);
}

/* --- The .elf ---------------------------------------------------------------------------------- */

/* A record as the .elf sees it. */
struct view {
	const struct hdr *h;
	uint32_t addr;
	const uint8_t *block, *stop;     /* the relocation streams */
	uint32_t start[ELFLOAD_REGIONS], end[ELFLOAD_REGIONS]; /* each region's positions */
	uint32_t base[ELFLOAD_REGIONS];  /* run addresses (the code's is its flash address) */
	uint32_t bytes[ELFLOAD_REGIONS]; /* each region's bytes in the record */
};

static void view(const struct appstore *s, uint32_t addr, struct view *v) {
	const struct hdr *h = hdr(s, addr);
	v->h = h;
	v->addr = addr;
	v->block = at(s, addr + h->relocs_off);
	v->stop = v->block + h->relocs_len;
	relocs_layout(h->code_size, h->hot_size, h->data_init, v->start, v->end);
	v->base[ELFLOAD_CODE] = addr + h->code_off;
	v->base[ELFLOAD_HOT] = h->hot_va;
	v->base[ELFLOAD_DATA] = h->data_va;
	v->bytes[ELFLOAD_CODE] = h->code_off;
	v->bytes[ELFLOAD_HOT] = h->hot_off;
	v->bytes[ELFLOAD_DATA] = h->data_off;
}

/* A region's length in the .elf (the code's without the veneers). */
static uint32_t region_len(const struct hdr *h, unsigned r) {
	return r == ELFLOAD_CODE ? h->veneers : r == ELFLOAD_HOT ? h->hot_size : h->data_init;
}

/* The word the .elf has at a site of stream KEY (cursor C), at OFF in region R. */
static uint32_t emitted(const struct appstore *s, const struct view *v, uint32_t key,
        const struct rcursor *c, unsigned r, uint32_t off) {
	const uint8_t *w = at(s, v->addr + v->bytes[r] + off);
	uint32_t word = rd32(w);
	if (RKEY_IS_IMPORT(key)) {
		uint32_t veneer = v->base[ELFLOAD_CODE] + v->h->veneers + 8 * RKEY_K(key);
		int32_t A;
		if (rword_addend(c->type, w, v->base[r] + off, rd32(at(s, veneer + 4)), veneer, &A))
			return word;
		return rword_original(c->type, c->blx, word, A);
	}
	if (!RKEY_PCREL(key))
		return word - v->base[RKEY_TGT(key)];
	return rword_original(c->type, c->blx, word, rword_canonical(c->type));
}

int appstore_elf_open(const struct appstore *s, const struct appstore_module *m,
        struct appstore_elf *e) {
	if (m->kind != APPSTORE_CONSOLE && m->kind != APPSTORE_UI && m->kind != APPSTORE_LIBRARY)
		return -EINVAL;
	if (m->unfinished)
		return -EIO;
	const struct hdr *h = hdr(s, m->addr);
	memset(e, 0, sizeof(*e));
	e->addr = m->addr;
	e->seq = m->seq;
	struct view v;
	view(s, m->addr, &v);
	if (relocs_check(v.block, h->relocs_len, v.start, v.end, h->nimports, e->nrel, &e->ncross) ||
	        memcmp(e->nrel, h->nrel, sizeof(e->nrel)) || e->ncross != h->ncross)
		return -EIO;
	const char *imp = (const char *)at(s, m->addr + h->imports_off);
	uint32_t o = 0, names = 0;
	for (uint32_t k = 0; k < 2 * h->nimports && o < h->imports_len; k++) {
		uint32_t n = (uint32_t)strlen(imp + o) + 1;
		if (!(k & 1))
			names += n;
		o += n;
	}
	e->imports_len = o;
	const char *entry = appstore_manifest(m, "entry", 0);
	bool exported = false;
	for (uint32_t p = o; entry && p < h->imports_len; p += (uint32_t)strlen(imp + p) + 1)
		exported |= !strcmp(imp + p, entry);
	if (entry && *entry && !exported && h->entry_off != ERASED) {
		e->entry_name = (uint32_t)(entry - m->manifest);
		e->entry_len = (uint32_t)strlen(entry) + 1;
	}
	e->nsyms = SYM_SECTIONS + e->ncross + h->nexports + (e->entry_len ? 1 : 0) + h->nimports;
	e->strtab_len = 1 + (h->imports_len - o) + e->entry_len + names;

	uint32_t len[SEC_COUNT] = {0};
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
		len[SEC_TEXT + r] = region_len(h, r);
		len[SEC_REL_TEXT + r] = 8 * e->nrel[r];
	}
	len[SEC_SYMTAB] = SYM_SIZE * e->nsyms;
	len[SEC_STRTAB] = e->strtab_len;
	len[SEC_MANIFEST] = h->manifest_len;
	len[SEC_IMPORTS] = o;
	len[SEC_EXPORTS] = h->imports_len - o;
	len[SEC_SHSTRTAB] = sizeof(shstrtab);
	uint32_t at_off = EHDR_SIZE;
	for (unsigned i = 1; i < SEC_COUNT; i++) {
		at_off = up4(at_off);
		e->off[i] = at_off;
		e->len[i] = len[i];
		if (i != SEC_BSS)
			at_off += len[i];
	}
	e->len[SEC_BSS] = h->data_size - h->data_init;
	e->shoff = up4(at_off);
	e->size = e->shoff + SEC_COUNT * SHDR_SIZE;
	return 0;
}

bool appstore_elf_check(const struct appstore *s, const struct appstore_elf *e, const char *name) {
	const struct appstore_module *m = appstore_find(s, name);
	return m && m->addr == e->addr && m->seq == e->seq;
}

static struct appstore_emit_cache *cache(struct appstore *s, const struct appstore_elf *e) {
	struct appstore_emit_cache *c = &s->emit;
	if (!c->valid || c->addr != e->addr || c->seq != e->seq) {
		memset(c, 0, sizeof(*c));
		c->valid = true;
		c->addr = e->addr;
		c->seq = e->seq;
	}
	return c;
}

/* A region's bytes, every site the record keeps in [OFF, OFF + LEN) as the .elf has it. The
 * cache keeps each stream's place: a read that goes on from the last one decodes from there. */
static void region_piece(struct appstore *s, const struct appstore_elf *e, const struct view *v,
        unsigned r, uint32_t off, uint32_t len, uint8_t *buf) {
	uint32_t n = region_len(v->h, r), sec = e->off[SEC_TEXT + r];
	if (off + len <= sec || off >= sec + n)
		return;
	piece(off, len, buf, sec, at(s, v->addr + v->bytes[r]), n);
	uint32_t from = off > sec ? off - sec : 0, to = off + len - sec < n ? off + len - sec : n;
	/* A site's word may start up to 3 bytes before the piece. */
	uint32_t ufrom = v->start[r] + (from >= 3 ? from - 3 : 0), uto = v->start[r] + to;
	uint32_t keep_from = uto >= v->start[r] + 3 ? uto - 3 : v->start[r];
	struct appstore_emit_cache *ec = cache(s, e);
	if (ufrom < ec->pos) {
		ec->pos = 0;
		memset(ec->item, 0, sizeof(ec->item));
		memset(ec->prev, 0, sizeof(ec->prev));
	}
	const uint8_t *p = v->block;
	struct rstream st;
	for (unsigned j = 0; relocs_stream(&p, v->stop, &st) > 0; j++) {
		if (!RKEY_IS_IMPORT(st.key) && RKEY_SRC(st.key) != r)
			continue;
		bool cached = j < APPSTORE_EMIT_STREAMS, saved = false;
		struct rcursor c;
		if (cached)
			rcursor_resume(&c, &st, ec->item[j], ec->prev[j]);
		else
			rcursor_init(&c, &st);
		while (rcursor_next(&c) > 0) {
			if (cached && !saved && c.pos >= keep_from) {
				ec->item[j] = (uint32_t)(c.item - st.items);
				ec->prev[j] = c.item_prev;
				saved = true;
			}
			if (c.pos >= uto)
				break;
			if (c.pos < ufrom || relocs_region(v->start, v->end, c.pos) != (int)r)
				continue;
			uint32_t o = c.pos - v->start[r];
			if (o > n || n - o < 4)
				continue;
			uint8_t w[4];
			wr32(w, emitted(s, v, st.key, &c, r, o));
			piece(off, len, buf, sec + o, w, 4);
		}
		if (cached && !saved) {
			ec->item[j] = st.len;
			ec->prev[j] = c.pos;
		}
	}
	if (ec->pos < keep_from)
		ec->pos = keep_from;
}

static void put_sym(uint8_t *p, uint32_t name, uint32_t value, uint8_t info, uint16_t shndx) {
	memset(p, 0, SYM_SIZE);
	wr32(p, name);
	wr32(p + 4, value);
	p[12] = info;
	wr16(p + 14, shndx);
}

/* The PC-relative own sites in block order (the branch targets' symbols): WANT's, going on from
 * the last one asked for. */
struct cross_walk {
	const uint8_t *p;
	struct rstream st;
	struct rcursor c;
	uint32_t next; /* the index the cursor gives next */
	bool in;
};

static bool cross_site(const struct view *v, struct cross_walk *w, uint32_t want) {
	for (;;) {
		if (w->in) {
			if (rcursor_next(&w->c) <= 0) {
				w->in = false;
				continue;
			}
			if (w->next++ == want)
				return true;
			continue;
		}
		if (relocs_stream(&w->p, v->stop, &w->st) <= 0)
			return false;
		if (RKEY_IS_IMPORT(w->st.key) || !RKEY_PCREL(w->st.key))
			continue;
		if (want >= w->next + w->st.count) {
			w->next += w->st.count;
			continue;
		}
		rcursor_init(&w->c, &w->st);
		w->in = true;
	}
}

/* Symbols [first, last) of the table. */
static void symtab_piece(const struct appstore *s, const struct appstore_elf *e,
        const struct view *v, uint32_t off, uint32_t len, uint8_t *buf) {
	uint32_t sec = e->off[SEC_SYMTAB];
	if (off + len <= sec || off >= sec + e->len[SEC_SYMTAB])
		return;
	const struct hdr *h = v->h;
	uint32_t first = off > sec ? (off - sec) / SYM_SIZE : 0;
	uint32_t last = (off + len - sec + SYM_SIZE - 1) / SYM_SIZE;
	if (last > e->nsyms)
		last = e->nsyms;
	const struct sexport *ex = (const struct sexport *)(const void *)at(s, e->addr + h->exports_off);
	const char *names = (const char *)at(s, e->addr + h->imports_off);
	uint32_t globals = SYM_SECTIONS + e->ncross;
	uint32_t imports_at = globals + h->nexports + (e->entry_len ? 1 : 0);
	struct cross_walk cw = {.p = v->block};
	/* String offsets: the export names, the entry, then the import names. */
	uint32_t str = 1, imp = 0, imp_str = 0, nexp = 0, nimp = 0;
	for (uint32_t i = first; i < last; i++) {
		uint8_t sym[SYM_SIZE];
		if (i == 0) {
			memset(sym, 0, SYM_SIZE);
		} else if (i < SYM_SECTIONS) {
			put_sym(sym, 0, 0, 0x03, (uint16_t)(SEC_TEXT + i - 1));
		} else if (i < globals) {
			memset(sym, 0, SYM_SIZE);
			if (cross_site(v, &cw, i - SYM_SECTIONS)) {
				int r = relocs_region(v->start, v->end, cw.c.pos);
				uint32_t o = cw.c.pos - v->start[r < 0 ? 0 : r];
				bool thumb;
				uint32_t T = rword_target(cw.c.type, at(s, e->addr + v->bytes[r < 0 ? 0 : r] + o),
				        v->base[r < 0 ? 0 : r] + o, &thumb);
				unsigned tgt = RKEY_TGT(cw.st.key);
				if (tgt < ELFLOAD_REGIONS)
					put_sym(sym, 0, T - v->base[tgt], thumb ? 2 : 0, (uint16_t)(SEC_TEXT + tgt));
				else
					put_sym(sym, 0, T, thumb ? 2 : 0, SHN_ABS);
			}
		} else if (i < imports_at) {
			uint32_t k = i - globals;
			while (nexp < k && nexp < h->nexports) {
				str += (uint32_t)strlen(names + e->imports_len + (str - 1)) + 1;
				nexp++;
			}
			if (k < h->nexports) {
				uint32_t region = ex[k].region;
				put_sym(sym, str, ex[k].off, region == ELFLOAD_DATA ? 0x11 : 0x12,
				        (uint16_t)(SEC_TEXT + region));
			} else {
				put_sym(sym, 1 + (h->imports_len - e->imports_len), h->entry_off,
				        h->entry_region == ELFLOAD_DATA ? 0x11 : 0x12,
				        (uint16_t)(SEC_TEXT + h->entry_region));
			}
		} else {
			uint32_t k = i - imports_at;
			if (imp_str == 0)
				imp_str = 1 + (h->imports_len - e->imports_len) + e->entry_len;
			while (nimp < k) {
				uint32_t n = (uint32_t)strlen(names + imp) + 1;
				imp_str += n;
				imp += n;
				imp += (uint32_t)strlen(names + imp) + 1;
				nimp++;
			}
			put_sym(sym, imp_str, 0, 0x10, 0);
		}
		piece(off, len, buf, sec + SYM_SIZE * i, sym, SYM_SIZE);
	}
}

static void strtab_piece(const struct appstore *s, const struct appstore_elf *e,
        const struct appstore_module *m, uint32_t off, uint32_t len, uint8_t *buf) {
	uint32_t sec = e->off[SEC_STRTAB];
	if (off + len <= sec || off >= sec + e->strtab_len)
		return;
	const struct hdr *h = hdr(s, e->addr);
	const char *names = (const char *)at(s, e->addr + h->imports_off);
	uint32_t exports_len = h->imports_len - e->imports_len;
	static const uint8_t zero = 0;
	piece(off, len, buf, sec, &zero, 1);
	piece(off, len, buf, sec + 1, names + e->imports_len, exports_len);
	if (e->entry_len)
		piece(off, len, buf, sec + 1 + exports_len, m->manifest + e->entry_name, e->entry_len);
	uint32_t o = sec + 1 + exports_len + e->entry_len;
	for (uint32_t p = 0; p < e->imports_len && o < off + len;) {
		uint32_t n = (uint32_t)strlen(names + p) + 1;
		piece(off, len, buf, o, names + p, n);
		o += n;
		p += n;
		p += (uint32_t)strlen(names + p) + 1;
	}
}

/* Entries [first, last) of region R's relocation section: the region's sites stream by stream.
 * The cache keeps the place after the last entry made, for a read that goes on from there. */
static void rel_piece(struct appstore *s, const struct appstore_elf *e, const struct view *v,
        unsigned r, uint32_t off, uint32_t len, uint8_t *buf) {
	uint32_t sec = e->off[SEC_REL_TEXT + r];
	if (off + len <= sec || off >= sec + e->len[SEC_REL_TEXT + r])
		return;
	uint32_t first = off > sec ? (off - sec) / 8 : 0, last = (off + len - sec + 7) / 8;
	if (last > e->nrel[r])
		last = e->nrel[r];
	uint32_t imports_at = SYM_SECTIONS + e->ncross + v->h->nexports + (e->entry_len ? 1 : 0);
	struct appstore_emit_cache *ec = cache(s, e);
	const uint8_t *next = v->block, *head = NULL;
	struct rstream st;
	struct rcursor c;
	uint32_t k = 0, cross = 0;
	bool in = false;
	if (ec->rel_valid && ec->rel_region == r && ec->rel_next == first) {
		head = next = v->block + ec->rel_stream;
		if (ec->rel_p == ERASED) {
			k = first;
			cross = ec->rel_cross;
		} else if (relocs_stream(&next, v->stop, &st) > 0) {
			rcursor_init(&c, &st);
			c.p = st.items + (ec->rel_p <= st.len ? ec->rel_p : st.len);
			c.pos = ec->rel_pos;
			c.bits = ec->rel_bits;
			c.base = ec->rel_base;
			c.type = ec->rel_type;
			c.blx = ec->rel_blx;
			k = first;
			cross = ec->rel_cross;
			in = true;
		} else {
			next = v->block;
		}
	}
	while (k < last) {
		if (!in) {
			head = next;
			if (relocs_stream(&next, v->stop, &st) <= 0)
				break;
			if (!RKEY_IS_IMPORT(st.key) && RKEY_SRC(st.key) != r) {
				cross += RKEY_PCREL(st.key) ? st.count : 0;
				continue;
			}
			rcursor_init(&c, &st);
			in = true;
		}
		if (rcursor_next(&c) <= 0) {
			in = false;
			continue;
		}
		bool imp = RKEY_IS_IMPORT(st.key), pcrel = !imp && RKEY_PCREL(st.key);
		if (relocs_region(v->start, v->end, c.pos) != (int)r)
			continue;
		if (k >= first) {
			uint32_t sym = imp ? imports_at + RKEY_K(st.key) : pcrel ? SYM_SECTIONS + cross
			                                                        : 1 + RKEY_TGT(st.key);
			uint8_t ent[8];
			wr32(ent, c.pos - v->start[r]);
			wr32(ent + 4, sym << 8 | rt_elf(c.type));
			piece(off, len, buf, sec + 8 * k, ent, 8);
		}
		k++;
		cross += pcrel;
	}
	if (in) {
		ec->rel_valid = true;
		ec->rel_region = r;
		ec->rel_next = k;
		ec->rel_stream = (uint32_t)(head - v->block);
		ec->rel_cross = cross;
		ec->rel_p = (uint32_t)(c.p - st.items);
		ec->rel_pos = c.pos;
		ec->rel_bits = c.bits;
		ec->rel_base = c.base;
		ec->rel_type = c.type;
		ec->rel_blx = c.blx;
	} else {
		/* At the next stream's header. */
		ec->rel_valid = k == last;
		ec->rel_region = r;
		ec->rel_next = k;
		ec->rel_stream = (uint32_t)(next - v->block);
		ec->rel_cross = cross;
		ec->rel_p = ERASED;
	}
}

static void shdr(uint8_t *p, uint32_t name, uint32_t type, uint32_t flags, uint32_t off,
        uint32_t size, uint32_t link, uint32_t info, uint32_t align, uint32_t entsize) {
	uint32_t f[10] = {name, type, flags, 0, off, size, link, info, align, entsize};
	for (unsigned i = 0; i < 10; i++)
		wr32(p + 4 * i, f[i]);
}

uint32_t appstore_elf_read(struct appstore *s, const struct appstore_elf *e, uint32_t off,
        void *buf_, uint32_t len) {
	uint8_t *buf = buf_;
	if (off >= e->size)
		return 0;
	if (len > e->size - off)
		len = e->size - off;
	memset(buf, 0, len);
	const struct appstore_module *m = NULL;
	for (unsigned i = 0; i < s->n && !m; i++)
		if (s->rec[i].addr == e->addr)
			m = &s->rec[i];
	if (!m)
		return 0;
	struct view v;
	view(s, e->addr, &v);
	const struct hdr *h = v.h;
	if (off < EHDR_SIZE) {
		uint8_t eh[EHDR_SIZE] = {0x7F, 'E', 'L', 'F', 1, 1, 1};
		wr16(eh + 16, 1);  /* ET_REL */
		wr16(eh + 18, 40); /* EM_ARM */
		wr32(eh + 20, 1);
		wr32(eh + 32, e->shoff);
		wr32(eh + 36, 0x05000000u); /* EABI version 5 */
		wr16(eh + 40, EHDR_SIZE);
		wr16(eh + 46, SHDR_SIZE);
		wr16(eh + 48, SEC_COUNT);
		wr16(eh + 50, SEC_SHSTRTAB);
		piece(off, len, buf, 0, eh, EHDR_SIZE);
	}
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++)
		region_piece(s, e, &v, r, off, len, buf);
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++)
		rel_piece(s, e, &v, r, off, len, buf);
	symtab_piece(s, e, &v, off, len, buf);
	strtab_piece(s, e, m, off, len, buf);
	piece(off, len, buf, e->off[SEC_MANIFEST], m->manifest, h->manifest_len);
	const char *names = (const char *)at(s, e->addr + h->imports_off);
	piece(off, len, buf, e->off[SEC_IMPORTS], names, e->imports_len);
	piece(off, len, buf, e->off[SEC_EXPORTS], names + e->imports_len, e->len[SEC_EXPORTS]);
	piece(off, len, buf, e->off[SEC_SHSTRTAB], shstrtab, sizeof(shstrtab));
	if (off + len > e->shoff) {
		uint8_t sh[SEC_COUNT * SHDR_SIZE] = {0};
		static const uint8_t flags[SEC_COUNT] = {0, 6, 6, 3, 3, 0x40, 0x40, 0x40};
		for (unsigned i = 1; i < SEC_COUNT; i++) {
			uint32_t type = i == SEC_BSS                              ? 8
			              : i >= SEC_REL_TEXT && i <= SEC_REL_DATA    ? 9
			              : i == SEC_SYMTAB                           ? 2
			              : i == SEC_STRTAB || i == SEC_SHSTRTAB      ? 3
			                                                          : 1;
			uint32_t link = type == 9 ? SEC_SYMTAB : type == 2 ? SEC_STRTAB : 0;
			uint32_t info = type == 9 ? i - SEC_REL_TEXT + SEC_TEXT
			              : type == 2 ? SYM_SECTIONS + e->ncross
			                          : 0;
			uint32_t align = i <= SEC_SYMTAB ? 4 : 1;
			uint32_t entsize = type == 9 ? 8 : type == 2 ? SYM_SIZE : 0;
			shdr(sh + i * SHDR_SIZE, sec_name[i], type, flags[i], e->off[i], e->len[i], link, info,
			        align, entsize);
		}
		piece(off, len, buf, e->shoff, sh, sizeof(sh));
	}
	return len;
}

const char *appstore_extension(int kind) {
	return kind == APPSTORE_LIBRARY ? ".so" : ".elf";
}

/* --- The .pkg89 -------------------------------------------------------------------------------- */

static bool same_bundle(const struct appstore_module *a, const char *bundle) {
	return a->kind == APPSTORE_RESOURCES ? !strcmp(a->name, bundle) : !strcmp(a->bundle, bundle);
}

/* The bundle's head: the module named as the bundle, else its first. */
static const struct appstore_module *head_of(const struct appstore *s, const char *bundle) {
	const struct appstore_module *first = NULL;
	for (unsigned i = 0; i < appstore_count(s); i++) {
		const struct appstore_module *m = appstore_at(s, i);
		if (m->kind == APPSTORE_RESOURCES || !same_bundle(m, bundle))
			continue;
		if (!strcmp(m->name, bundle))
			return m;
		if (!first)
			first = m;
	}
	return first;
}

/* Whether live record I is its package's first (installed before the others of the bundle). */
static bool package_first(const struct appstore *s, unsigned i) {
	for (unsigned j = 0; j < s->n; j++)
		if (s->live[j] && installed_before(&s->rec[j], &s->rec[i]) &&
		        !strcmp(s->rec[j].bundle, s->rec[i].bundle))
			return false;
	return true;
}

const char *appstore_package_at(const struct appstore *s, unsigned index) {
	bool first[APPSTORE_MAX];
	for (unsigned i = 0; i < s->n; i++)
		first[i] = s->live[i] && package_first(s, i);
	for (unsigned i = 0; i < s->n; i++) {
		if (!first[i])
			continue;
		unsigned before = 0;
		for (unsigned j = 0; j < s->n; j++)
			before += first[j] && installed_before(&s->rec[j], &s->rec[i]);
		if (before == index)
			return s->rec[i].bundle;
	}
	return NULL;
}

/* A member but the manifest has its CRC behind its bytes (a data descriptor), so that reading the
 * file from its start needs no pass over it first. */
#define DESC_SIZE 16u

/* The zip's members: 0 the manifest, 1..nmod the modules, then the files. */
static uint32_t member_count(const struct appstore_pkg *p) {
	return 1 + p->nmod + p->nfile;
}

static const struct appstore_module *res_of(const struct appstore *s, const struct appstore_pkg *p);

/* Match fw89pkg.py after dependency ordering, including library-only packages. */
static const struct appstore_module *main_module(
        const struct appstore *s, const struct appstore_pkg *p) {
	const struct appstore_module *library = NULL;
	for (unsigned k = 0; k < p->nmod; k++) {
		const struct appstore_module *m = appstore_find(s, p->mod[k]);
		if (m && m->kind != APPSTORE_LIBRARY)
			return m;
		if (!library || (m && !strcmp(m->name, p->bundle)))
			library = m;
	}
	return library;
}

/* The package's manifest (fw89pkg.py pkg), a line at a time: its bytes that fall in [OFF,
 * OFF + LEN) of the file go to BUF (it starts at BASE), and its CRC to *CRC. Its length. */
static uint32_t manifest_walk(const struct appstore *s, const struct appstore_pkg *p, uint32_t base,
        uint32_t off, uint32_t len, uint8_t *buf, uint32_t *crc) {
	const struct appstore_module *res = res_of(s, p), *head = main_module(s, p);
	const char *title = head ? appstore_title(head->manifest, head->manifest_len) : NULL;
	unsigned titles = title ? 1 : 0;
	uint32_t o = 0, size = res ? res->size : 0;
	for (unsigned k = 0; k < p->nmod; k++) {
		const struct appstore_module *m = appstore_find(s, p->mod[k]);
		size += m ? m->size : 0;
	}
	unsigned lists = 3 + titles + 1;
	for (unsigned i = 0; i < lists + p->nmod + p->nfile; i++) {
		char line[APPSTORE_NAME_MAX + 128];
		int n;
		if (i == 0)
			n = snprintf(line, sizeof(line), "fw89-package=2\n");
		else if (i == 1)
			n = snprintf(line, sizeof(line), "name=%s\n", p->bundle);
		else if (i == 2)
			n = snprintf(line, sizeof(line), "version=%s\n", p->version);
		else if (i < 3 + titles)
			n = snprintf(line, sizeof(line), "title=%s\n", title);
		else if (i < lists)
			n = snprintf(line, sizeof(line), "size=%lu\n", (unsigned long)size);
		else if (i < lists + p->nmod)
			n = snprintf(line, sizeof(line), "bin=modules/%s.bin\n", p->mod[i - lists]);
		else {
			const uint8_t *bytes;
			uint32_t l;
			const char *name = appstore_resource_at(s, res, i - lists - p->nmod, &bytes, &l);
			n = snprintf(line, sizeof(line), "res=%s\n", name ? name : "");
		}
		if (n < 0 || (size_t)n >= sizeof(line))
			n = 0;
		if (buf)
			piece(off, len, buf, base + o, line, (uint32_t)n);
		if (crc)
			*crc = appstore_crc32(*crc, line, (size_t)n);
		o += (uint32_t)n;
	}
	return o;
}

static const struct appstore_module *res_of(const struct appstore *s, const struct appstore_pkg *p) {
	for (unsigned i = 0; i < s->n; i++)
		if (p->res_addr && s->rec[i].addr == p->res_addr)
			return &s->rec[i];
	return NULL;
}

/* Member I's name (into NAME), its bytes in flash when they are there as they are, its size. */
static uint32_t member(const struct appstore *s, const struct appstore_pkg *p, unsigned i,
        char *name, size_t nlen, const uint8_t **bytes) {
	*bytes = NULL;
	if (i == 0) {
		snprintf(name, nlen, "manifest");
		return p->manifest_len;
	}
	if (i <= p->nmod) {
		snprintf(name, nlen, "modules/%s.bin", p->mod[i - 1]);
		return p->bin[i - 1].size;
	}
	uint32_t len = 0;
	const char *n = appstore_resource_at(s, res_of(s, p), i - 1 - p->nmod, bytes, &len);
	snprintf(name, nlen, "share/%s", n ? n : "");
	return len;
}

int appstore_pkg_open(const struct appstore *s, const char *bundle, struct appstore_pkg *p) {
	memset(p, 0, sizeof(*p));
	const struct appstore_module *m = head_of(s, bundle);
	for (unsigned i = 0; i < appstore_count(s) && !m; i++)
		if (appstore_at(s, i)->kind == APPSTORE_RESOURCES && same_bundle(appstore_at(s, i), bundle))
			m = appstore_at(s, i);
	if (!m)
		return -ENOENT;
	snprintf(p->bundle, sizeof(p->bundle), "%s", bundle);
	snprintf(p->version, sizeof(p->version), "%s", m->version);
	for (unsigned i = 0; i < appstore_count(s); i++) {
		const struct appstore_module *r = appstore_at(s, i);
		if (!same_bundle(r, p->bundle))
			continue;
		if (r->kind == APPSTORE_RESOURCES) {
			if (r->res_count > APPSTORE_PKG_FILES)
				return -E2BIG;
			p->res_addr = r->addr;
			p->res_seq = r->seq;
			p->nfile = r->res_count;
			continue;
		}
		if (p->nmod == APPSTORE_PKG_MODULES)
			return -E2BIG;
		if (r->unfinished)
			return -EIO;
		const struct hdr *h = hdr(s, r->addr);
		p->bin[p->nmod] =
		        (struct appstore_bin){r->addr, r->seq, 4 + h->used - HDR_OFF + 8 * h->nimports};
		snprintf(p->mod[p->nmod++], APPSTORE_NAME_MAX + 1, "%s", r->name);
	}
	p->manifest_len = manifest_walk(s, p, 0, 0, 0, NULL, &p->crc[0]);
	p->crc_done[0] = p->manifest_len;
	uint32_t o = 0, cd = 0;
	for (unsigned i = 0; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		p->local[i] = o;
		o += 30 + (uint32_t)strlen(name) + size + (i ? DESC_SIZE : 0);
		cd += 46 + (uint32_t)strlen(name);
	}
	p->cd = o;
	p->cd_len = cd;
	p->size = o + cd + 22;
	return 0;
}

bool appstore_pkg_check(const struct appstore *s, const struct appstore_pkg *p) {
	for (unsigned i = 0; i < p->nmod; i++) {
		const struct appstore_module *m = appstore_find(s, p->mod[i]);
		if (!m || m->addr != p->bin[i].addr || m->seq != p->bin[i].seq)
			return false;
	}
	if (!p->res_addr)
		return true;
	const struct appstore_module *r = res_of(s, p);
	return r && r->seq == p->res_seq;
}

/* Bytes [A, B) of member I, just read into BUF, into its CRC when they go on from what it has. */
static void sum_read(struct appstore_pkg *p, unsigned i, uint32_t a, uint32_t b, const uint8_t *buf) {
	uint32_t done = p->crc_done[i];
	if (done < a || done >= b)
		return;
	p->crc[i] = appstore_crc32(p->crc[i], buf + (done - a), b - done);
	p->crc_done[i] = b;
}

/* A local export uses the installed address and veneers as the source
 * for relocation. Keep standalone /app/bin and /app/lib exports as ELF. */
static uint32_t binary_read(const struct appstore *s, const struct appstore_bin *b, uint32_t off,
        uint8_t *buf, uint32_t len) {
	if (off >= b->size)
		return 0;
	if (len > b->size - off)
		len = b->size - off;
	const struct hdr *h = hdr(s, b->addr);
	uint32_t meta = h->code_off - HDR_OFF, ven = 8 * h->nimports;
	uint8_t addr[4];
	wr32(addr, b->addr);
	piece(off, len, buf, 0, addr, 4);
	piece(off, len, buf, 4, at(s, b->addr + HDR_OFF), meta);
	if (ven)
		piece(off, len, buf, 4 + meta, at(s, b->addr + h->code_off + h->veneers), ven);
	piece(off, len, buf, 4 + meta + ven, at(s, b->addr + h->code_off), h->used - h->code_off);
	return len;
}

int appstore_pkg_sum(struct appstore *s, struct appstore_pkg *p, uint32_t off, uint32_t len) {
	for (unsigned i = 1; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		uint32_t desc = p->local[i] + 30 + (uint32_t)strlen(name) + size;
		if (p->crc_done[i] == size || (off < p->cd && (off < desc || off >= desc + DESC_SIZE)))
			continue;
		if (bytes) {
			uint32_t n = size - p->crc_done[i] < len ? size - p->crc_done[i] : len;
			p->crc[i] = appstore_crc32(p->crc[i], bytes + p->crc_done[i], n);
			p->crc_done[i] += n;
			return 1;
		}
		uint8_t chunk[512];
		while (len && p->crc_done[i] < size) {
			uint32_t n = binary_read(s, &p->bin[i - 1], p->crc_done[i], chunk,
			        len < sizeof(chunk) ? len : (uint32_t)sizeof(chunk));
			if (!n)
				return -EIO;
			p->crc[i] = appstore_crc32(p->crc[i], chunk, n);
			p->crc_done[i] += n;
			len -= n;
		}
		return 1;
	}
	return 0;
}

#define ZIP_DESCRIPTOR 8u /* general purpose bit 3 */

/* With FLAGS ZIP_DESCRIPTOR the CRC is 0 here; the sizes, which are known, stay for the tools that
 * read a zip without its directory. */
static void local_header(uint8_t *h, uint16_t flags, uint32_t crc, uint32_t size, uint32_t nlen) {
	memset(h, 0, 30);
	wr32(h, 0x04034b50u);
	wr16(h + 4, 20);
	wr16(h + 6, flags);
	wr16(h + 12, 0x21); /* 1980-01-01 */
	wr32(h + 14, crc);
	wr32(h + 18, size);
	wr32(h + 22, size);
	wr16(h + 26, nlen);
}

uint32_t appstore_pkg_read(struct appstore *s, struct appstore_pkg *p, uint32_t off,
        void *buf_, uint32_t len) {
	uint8_t *buf = buf_;
	if (off >= p->size)
		return 0;
	if (len > p->size - off)
		len = p->size - off;
	/* Not into a CRC that isn't done: the bytes before it finish it. */
	for (unsigned i = 1; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		if (p->crc_done[i] == size)
			continue;
		uint32_t desc = p->local[i] + 30 + (uint32_t)strlen(name) + size;
		uint32_t stop = off < desc ? desc : p->cd;
		if (off < stop && len > stop - off)
			len = stop - off;
	}
	memset(buf, 0, len);
	uint32_t cdo = p->cd;
	for (unsigned i = 0; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		uint32_t nlen = (uint32_t)strlen(name), lo = p->local[i];
		uint8_t h[46];
		uint16_t flags = i ? ZIP_DESCRIPTOR : 0;
		if (off < lo + 30 + nlen + size + (i ? DESC_SIZE : 0) && off + len > lo) {
			local_header(h, flags, i ? 0 : p->crc[i], size, nlen);
			piece(off, len, buf, lo, h, 30);
			piece(off, len, buf, lo + 30, name, nlen);
			uint32_t data = lo + 30 + nlen;
			if (i == 0) {
				manifest_walk(s, p, data, off, len, buf, NULL);
			} else if (off < data + size && off + len > data) {
				uint32_t a = off > data ? off - data : 0;
				uint32_t b = off + len < data + size ? off + len - data : size;
				uint8_t *to = buf + (data + a - off);
				if (bytes)
					memcpy(to, bytes + a, b - a);
				else
					binary_read(s, &p->bin[i - 1], a, to, b - a);
				sum_read(p, i, a, b, to);
			}
			if (i) {
				uint8_t d[DESC_SIZE];
				wr32(d, 0x08074b50u);
				wr32(d + 4, p->crc[i]);
				wr32(d + 8, size);
				wr32(d + 12, size);
				piece(off, len, buf, data + size, d, DESC_SIZE);
			}
		}
		if (off < cdo + 46 + nlen && off + len > cdo) {
			memset(h, 0, sizeof(h));
			wr32(h, 0x02014b50u);
			wr16(h + 4, 20);
			wr16(h + 6, 20);
			wr16(h + 8, flags);
			wr16(h + 14, 0x21);
			wr32(h + 16, p->crc[i]);
			wr32(h + 20, size);
			wr32(h + 24, size);
			wr16(h + 28, nlen);
			wr32(h + 42, lo);
			piece(off, len, buf, cdo, h, 46);
			piece(off, len, buf, cdo + 46, name, nlen);
		}
		cdo += 46 + nlen;
	}
	uint8_t eocd[22] = {0};
	wr32(eocd, 0x06054b50u);
	wr16(eocd + 8, member_count(p));
	wr16(eocd + 10, member_count(p));
	wr32(eocd + 12, p->cd_len);
	wr32(eocd + 16, p->cd);
	piece(off, len, buf, p->cd + p->cd_len, eocd, 22);
	return len;
}
