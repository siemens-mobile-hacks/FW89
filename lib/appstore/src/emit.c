/* SPDX-License-Identifier: MIT */
/*
 * The packages again (appstore/appstore.h, D111): a record rebuilt into a relocatable .elf, and a
 * bundle into a .pkg89 (a zip of stored members), any range of either made when it is read.
 *
 * The .elf has one section per region (.text without the veneers, .fw89.hot, .data and .bss),
 * one relocation section for each, and one local symbol per relocation: the target the record
 * keeps (a region and offset, or an absolute value), so every relocated word gets back the
 * addend the original had and the regions' bytes are the original's. Globals: the exports, the
 * entry when it isn't one, then the imports. ELF for the ARM Architecture (AAELF) names the
 * relocations.
 */
#include "appstore/appstore.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "record.h"

enum { R_ARM_ABS32 = 2, R_ARM_REL32 = 3, R_ARM_PC24 = 1, R_ARM_THM_CALL = 10, R_ARM_CALL = 28,
	R_ARM_JUMP24 = 29, R_ARM_TARGET1 = 38 };

/* The .elf's sections, in file order; SEC_SHDR is the section header table. */
enum { SEC_TEXT = 1, SEC_HOT, SEC_DATA, SEC_BSS, SEC_REL_TEXT, SEC_REL_HOT, SEC_REL_DATA,
	SEC_SYMTAB, SEC_STRTAB, SEC_MANIFEST, SEC_IMPORTS, SEC_EXPORTS, SEC_SHSTRTAB, SEC_COUNT };

#define EHDR_SIZE 52u
#define SHDR_SIZE 40u
#define SYM_SIZE  16u
#define SHN_ABS   0xFFF1u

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

static const struct srel *rels(const struct appstore *s, const struct appstore_elf *e) {
	return (const struct srel *)(const void *)at(s, e->addr + hdr(s, e->addr)->relocs_off);
}

/* Copies what of the piece [POFF, POFF + PLEN) of the file lies in [OFF, OFF + LEN) to BUF. */
static void piece(uint32_t off, uint32_t len, uint8_t *buf, uint32_t poff, const void *src,
        uint32_t plen) {
	uint32_t a = poff > off ? poff : off, b = poff + plen < off + len ? poff + plen : off + len;
	if (a < b)
		memcpy(buf + (a - off), (const uint8_t *)src + (a - poff), b - a);
}

/* --- The .elf ---------------------------------------------------------------------------------- */

static uint32_t region_bytes(const struct hdr *h, unsigned r, uint32_t *rec_off) {
	*rec_off = r == ELFLOAD_CODE ? h->code_off : r == ELFLOAD_HOT ? h->hot_off : h->data_off;
	return r == ELFLOAD_CODE ? h->veneers : r == ELFLOAD_HOT ? h->hot_size : h->data_init;
}

/* The first of a region's sorted relocations at or after OFFSET. */
static uint32_t lower(const struct srel *rel, uint32_t lo, uint32_t hi, uint32_t offset) {
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		if (rel[mid].offset < offset)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

int appstore_elf_open(const struct appstore *s, const struct appstore_module *m,
        struct appstore_elf *e) {
	if (!m->sorted)
		return -EAGAIN;
	if (m->kind != APPSTORE_CONSOLE && m->kind != APPSTORE_UI && m->kind != APPSTORE_LIBRARY)
		return -EINVAL;
	const struct hdr *h = hdr(s, m->addr);
	memset(e, 0, sizeof(*e));
	e->addr = m->addr;
	e->seq = m->seq;
	e->nrel = h->nrelocs;
	const struct srel *rel = (const struct srel *)(const void *)at(s, m->addr + h->relocs_off);
	for (unsigned r = 0, k = 0; r < ELFLOAD_REGIONS; r++) {
		uint32_t lo = k, hi = h->nrelocs;
		while (lo < hi) {
			uint32_t mid = lo + (hi - lo) / 2;
			if (rel[mid].region <= r)
				lo = mid + 1;
			else
				hi = mid;
		}
		e->run[r] = k;
		e->runs[r] = lo - k;
		k = lo;
	}
	if (e->run[ELFLOAD_DATA] + e->runs[ELFLOAD_DATA] != h->nrelocs)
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
	e->nsyms = 1 + h->nrelocs + h->nexports + (e->entry_len ? 1 : 0) + h->nimports;
	e->strtab_len = 1 + (h->imports_len - o) + e->entry_len + names;

	uint32_t len[SEC_COUNT] = {0}, rec_off;
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
		len[SEC_TEXT + r] = region_bytes(h, r, &rec_off);
		len[SEC_REL_TEXT + r] = 8 * e->runs[r];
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

/* The word a relocation's place held in the .elf: the addend back in the field it was taken
 * from, the instruction's other bits kept (a BLX made for a Thumb target is a BL again). */
static uint32_t original(const struct srel *r, uint32_t word) {
	uint32_t A = (uint32_t)r->addend;
	bool blx = r->type & SREL_BLX;
	switch (r->type & ~SREL_BLX) {
	case R_ARM_ABS32:
	case R_ARM_TARGET1:
	case R_ARM_REL32:
		return A;
	case R_ARM_PC24:
	case R_ARM_CALL:
	case R_ARM_JUMP24:
		if (blx || (A & 2))
			return 0xFA000000u | (A & 2) << 23 | ((A >> 2) & 0xFFFFFF);
		if ((word >> 25) == 0x7D)
			word = 0xEB000000u;
		return (word & 0xFF000000u) | ((A >> 2) & 0xFFFFFF);
	case R_ARM_THM_CALL:
		return (0xF000u | ((A >> 12) & 0x7FF)) | ((blx ? 0xE800u : 0xF800u) | ((A >> 1) & 0x7FF)) << 16;
	default:
		return word;
	}
}

static void region_piece(const struct appstore *s, const struct appstore_elf *e, unsigned r,
        uint32_t off, uint32_t len, uint8_t *buf) {
	const struct hdr *h = hdr(s, e->addr);
	uint32_t rec_off, n = region_bytes(h, r, &rec_off), sec = e->off[SEC_TEXT + r];
	if (off + len <= sec || off >= sec + n)
		return;
	const uint8_t *bytes = at(s, e->addr + rec_off);
	piece(off, len, buf, sec, bytes, n);
	const struct srel *rel = rels(s, e);
	uint32_t from = off > sec ? off - sec : 0, to = off + len - sec;
	uint32_t k = lower(rel, e->run[r], e->run[r] + e->runs[r], from >= 3 ? from - 3 : 0);
	for (; k < e->run[r] + e->runs[r] && rel[k].offset < to; k++) {
		if (rel[k].offset + 4 > n)
			continue;
		uint8_t w[4];
		wr32(w, original(&rel[k], rd32(bytes + rel[k].offset)));
		piece(off, len, buf, sec + rel[k].offset, w, 4);
	}
}

static void put_sym(uint8_t *p, uint32_t name, uint32_t value, uint8_t info, uint16_t shndx) {
	memset(p, 0, SYM_SIZE);
	wr32(p, name);
	wr32(p + 4, value);
	p[12] = info;
	wr16(p + 14, shndx);
}

/* Symbols [first, last) of the table: the relocations' locals, then the globals. */
static void symtab_piece(const struct appstore *s, const struct appstore_elf *e, uint32_t off,
        uint32_t len, uint8_t *buf) {
	uint32_t sec = e->off[SEC_SYMTAB];
	if (off + len <= sec || off >= sec + e->len[SEC_SYMTAB])
		return;
	const struct hdr *h = hdr(s, e->addr);
	uint32_t first = off > sec ? (off - sec) / SYM_SIZE : 0;
	uint32_t last = (off + len - sec + SYM_SIZE - 1) / SYM_SIZE;
	if (last > e->nsyms)
		last = e->nsyms;
	const struct srel *rel = rels(s, e);
	const struct sexport *ex = (const struct sexport *)(const void *)at(s, e->addr + h->exports_off);
	const char *names = (const char *)at(s, e->addr + h->imports_off);
	uint32_t globals = 1 + h->nrelocs, imports_at = globals + h->nexports + (e->entry_len ? 1 : 0);
	/* String offsets: the export names, the entry, then the import names. */
	uint32_t str = 1, imp = 0, imp_str = 0, nexp = 0, nimp = 0;
	for (uint32_t i = first; i < last; i++) {
		uint8_t sym[SYM_SIZE];
		if (i == 0) {
			memset(sym, 0, SYM_SIZE);
		} else if (i < globals) {
			const struct srel *r = &rel[i - 1];
			if (r->import >= 0 || r->target_region == ELFLOAD_ABSOLUTE)
				put_sym(sym, 0, r->import >= 0 ? 0 : r->target, 0, SHN_ABS);
			else
				put_sym(sym, 0, r->target, r->thumb ? 2 : 0, (uint16_t)(SEC_TEXT + r->target_region));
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

static void rel_piece(const struct appstore *s, const struct appstore_elf *e, unsigned r,
        uint32_t off, uint32_t len, uint8_t *buf) {
	uint32_t sec = e->off[SEC_REL_TEXT + r];
	if (off + len <= sec || off >= sec + e->len[SEC_REL_TEXT + r])
		return;
	const struct hdr *h = hdr(s, e->addr);
	const struct srel *rel = rels(s, e);
	uint32_t imports_at = 1 + h->nrelocs + h->nexports + (e->entry_len ? 1 : 0);
	uint32_t first = off > sec ? (off - sec) / 8 : 0, last = (off + len - sec + 7) / 8;
	if (last > e->runs[r])
		last = e->runs[r];
	for (uint32_t i = first; i < last; i++) {
		uint32_t k = e->run[r] + i;
		uint32_t sym = rel[k].import >= 0 ? imports_at + (uint32_t)rel[k].import : 1 + k;
		uint8_t ent[8];
		wr32(ent, rel[k].offset);
		wr32(ent + 4, sym << 8 | (rel[k].type & ~SREL_BLX));
		piece(off, len, buf, sec + 8 * i, ent, 8);
	}
}

static void shdr(uint8_t *p, uint32_t name, uint32_t type, uint32_t flags, uint32_t off,
        uint32_t size, uint32_t link, uint32_t info, uint32_t align, uint32_t entsize) {
	uint32_t f[10] = {name, type, flags, 0, off, size, link, info, align, entsize};
	for (unsigned i = 0; i < 10; i++)
		wr32(p + 4 * i, f[i]);
}

uint32_t appstore_elf_read(const struct appstore *s, const struct appstore_elf *e, uint32_t off,
        void *buf_, uint32_t len) {
	uint8_t *buf = buf_;
	if (off >= e->size)
		return 0;
	if (len > e->size - off)
		len = e->size - off;
	memset(buf, 0, len);
	const struct hdr *h = hdr(s, e->addr);
	const struct appstore_module *m = NULL;
	for (unsigned i = 0; i < s->n && !m; i++)
		if (s->rec[i].addr == e->addr)
			m = &s->rec[i];
	if (!m)
		return 0;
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
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
		region_piece(s, e, r, off, len, buf);
		rel_piece(s, e, r, off, len, buf);
	}
	symtab_piece(s, e, off, len, buf);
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
			uint32_t info = type == 9 ? i - SEC_REL_TEXT + SEC_TEXT : type == 2 ? 1 + h->nrelocs : 0;
			uint32_t align = i <= SEC_SYMTAB ? 4 : 1;
			uint32_t entsize = type == 9 ? 8 : type == 2 ? SYM_SIZE : 0;
			shdr(sh + i * SHDR_SIZE, sec_name[i], type, flags[i], e->off[i], e->len[i], link, info,
			        align, entsize);
		}
		piece(off, len, buf, e->shoff, sh, sizeof(sh));
	}
	return len;
}

/* --- The .pkg89 -------------------------------------------------------------------------------- */

static uint32_t crc32_add(uint32_t crc, const void *p, size_t len) {
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
			table[i] = c;
		}
	const uint8_t *b = p;
	crc = ~crc;
	while (len--)
		crc = table[(crc ^ *b++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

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

bool appstore_pkg_head(const struct appstore *s, const struct appstore_module *m) {
	if (m->kind == APPSTORE_RESOURCES || head_of(s, m->bundle) != m)
		return false;
	unsigned n = 0;
	for (unsigned i = 0; i < appstore_count(s); i++)
		n += same_bundle(appstore_at(s, i), m->bundle);
	return n > 1;
}

/* The zip's members: 0 the manifest, 1..nmod the modules, then the files. */
static uint32_t member_count(const struct appstore_pkg *p) {
	return 1 + p->nmod + p->nfile;
}

static const struct appstore_module *res_of(const struct appstore *s, const struct appstore_pkg *p);

/* The package's manifest (fw89pkg.py pkg), a line at a time: its bytes that fall in [OFF,
 * OFF + LEN) of the file go to BUF (it starts at BASE), and its CRC to *CRC. Its length. */
static uint32_t manifest_walk(const struct appstore *s, const struct appstore_pkg *p, uint32_t base,
        uint32_t off, uint32_t len, uint8_t *buf, uint32_t *crc) {
	const struct appstore_module *res = res_of(s, p);
	uint32_t o = 0;
	for (unsigned i = 0; i < 3 + p->nmod + p->nfile; i++) {
		char line[APPSTORE_NAME_MAX + 128];
		int n;
		if (i == 0)
			n = snprintf(line, sizeof(line), "fw89-package=1\n");
		else if (i == 1)
			n = snprintf(line, sizeof(line), "name=%s\n", p->bundle);
		else if (i == 2)
			n = snprintf(line, sizeof(line), "version=%s\n", p->version);
		else if (i < 3 + p->nmod)
			n = snprintf(line, sizeof(line), "elf=%s.elf\n", p->mod[i - 3]);
		else {
			const uint8_t *bytes;
			uint32_t l;
			const char *name = appstore_resource_at(s, res, i - 3 - p->nmod, &bytes, &l);
			n = snprintf(line, sizeof(line), "res=%s\n", name ? name : "");
		}
		if (n < 0 || (size_t)n >= sizeof(line))
			n = 0;
		if (buf)
			piece(off, len, buf, base + o, line, (uint32_t)n);
		if (crc)
			*crc = crc32_add(*crc, line, (size_t)n);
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
		snprintf(name, nlen, "%s.elf", p->mod[i - 1]);
		return p->elf[i - 1].size;
	}
	uint32_t len = 0;
	const char *n = appstore_resource_at(s, res_of(s, p), i - 1 - p->nmod, bytes, &len);
	snprintf(name, nlen, "share/%s", n ? n : "");
	return len;
}

int appstore_pkg_open(const struct appstore *s, const struct appstore_module *m,
        struct appstore_pkg *p) {
	memset(p, 0, sizeof(*p));
	snprintf(p->bundle, sizeof(p->bundle), "%s", m->bundle);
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
		int ret = appstore_elf_open(s, r, &p->elf[p->nmod]);
		if (ret)
			return ret;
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
		o += 30 + (uint32_t)strlen(name) + size;
		cd += 46 + (uint32_t)strlen(name);
	}
	p->cd = o;
	p->cd_len = cd;
	p->size = o + cd + 22;
	return 0;
}

bool appstore_pkg_check(const struct appstore *s, const struct appstore_pkg *p) {
	for (unsigned i = 0; i < p->nmod; i++)
		if (!appstore_elf_check(s, &p->elf[i], p->mod[i]))
			return false;
	if (!p->res_addr)
		return true;
	const struct appstore_module *r = res_of(s, p);
	return r && r->seq == p->res_seq;
}

int appstore_pkg_sum(const struct appstore *s, struct appstore_pkg *p, uint32_t len) {
	for (unsigned i = 1; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		if (p->crc_done[i] == size)
			continue;
		if (bytes) {
			uint32_t n = size - p->crc_done[i] < len ? size - p->crc_done[i] : len;
			p->crc[i] = crc32_add(p->crc[i], bytes + p->crc_done[i], n);
			p->crc_done[i] += n;
			return 1;
		}
		uint8_t chunk[512];
		while (len && p->crc_done[i] < size) {
			uint32_t n = appstore_elf_read(s, &p->elf[i - 1], p->crc_done[i], chunk,
			        len < sizeof(chunk) ? len : (uint32_t)sizeof(chunk));
			if (!n)
				return -EIO;
			p->crc[i] = crc32_add(p->crc[i], chunk, n);
			p->crc_done[i] += n;
			len -= n;
		}
		return 1;
	}
	return 0;
}

static void local_header(uint8_t *h, uint32_t crc, uint32_t size, uint32_t nlen) {
	memset(h, 0, 30);
	wr32(h, 0x04034b50u);
	wr16(h + 4, 20);
	wr16(h + 12, 0x21); /* 1980-01-01 */
	wr32(h + 14, crc);
	wr32(h + 18, size);
	wr32(h + 22, size);
	wr16(h + 26, nlen);
}

uint32_t appstore_pkg_read(const struct appstore *s, const struct appstore_pkg *p, uint32_t off,
        void *buf_, uint32_t len) {
	uint8_t *buf = buf_;
	if (off >= p->size)
		return 0;
	if (len > p->size - off)
		len = p->size - off;
	memset(buf, 0, len);
	uint32_t cdo = p->cd;
	for (unsigned i = 0; i < member_count(p); i++) {
		char name[112];
		const uint8_t *bytes;
		uint32_t size = member(s, p, i, name, sizeof(name), &bytes);
		uint32_t nlen = (uint32_t)strlen(name), lo = p->local[i];
		uint8_t h[46];
		if (off < lo + 30 + nlen + size && off + len > lo) {
			local_header(h, p->crc[i], size, nlen);
			piece(off, len, buf, lo, h, 30);
			piece(off, len, buf, lo + 30, name, nlen);
			uint32_t data = lo + 30 + nlen;
			if (i == 0) {
				manifest_walk(s, p, data, off, len, buf, NULL);
			} else if (bytes) {
				piece(off, len, buf, data, bytes, size);
			} else if (i && off < data + size && off + len > data) {
				uint32_t a = off > data ? off - data : 0;
				uint32_t b = off + len < data + size ? off + len - data : size;
				appstore_elf_read(s, &p->elf[i - 1], a, buf + (data + a - off), b - a);
			}
		}
		if (off < cdo + 46 + nlen && off + len > cdo) {
			memset(h, 0, sizeof(h));
			wr32(h, 0x02014b50u);
			wr16(h + 4, 20);
			wr16(h + 6, 20);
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
