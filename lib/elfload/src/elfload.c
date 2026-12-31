/* SPDX-License-Identifier: MIT */
/* lib/elfload: see elfload/elfload.h. ELF for the ARM Architecture (AAELF) names the relocations. */
#include "elfload/elfload.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	SHT_SYMTAB = 2,
	SHT_STRTAB = 3,
	SHT_RELA = 4,
	SHT_NOBITS = 8,
	SHT_REL = 9,
	SHF_WRITE = 1,
	SHF_ALLOC = 2,
	SHN_UNDEF = 0,
	SHN_LORESERVE = 0xFF00,
	SHN_ABS = 0xFFF1,
	SHN_COMMON = 0xFFF2,
	STB_LOCAL = 0,
	STT_FUNC = 2,
	R_ARM_NONE = 0,
	R_ARM_PC24 = 1,
	R_ARM_ABS32 = 2,
	R_ARM_REL32 = 3,
	R_ARM_THM_CALL = 10,
	R_ARM_CALL = 28,
	R_ARM_JUMP24 = 29,
	R_ARM_TARGET1 = 38,
	R_ARM_V4BX = 40,
};

#define NOT_PLACED   0xFF
#define VENEER_LDR   0xE51FF004u /* ldr pc, [pc, #-4] */
#define SHDR_SIZE    40
#define SYM_SIZE     16
#define REL_SIZE     8

struct shdr {
	uint32_t name, type, flags, addr, offset, size, link, info, align, entsize;
};

struct sym {
	uint32_t name, value, size;
	uint8_t info, other;
	uint16_t shndx;
};

static uint32_t rd32(const void *p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static uint16_t rd16(const void *p) {
	uint16_t v;
	memcpy(&v, p, 2);
	return v;
}

static void wr32(void *p, uint32_t v) {
	memcpy(p, &v, 4);
}

static void wr16(void *p, uint16_t v) {
	memcpy(p, &v, 2);
}

static int fail(struct elfload *m, int err, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m->error, sizeof(m->error), fmt, ap);
	va_end(ap);
	return err;
}

static struct shdr section(const struct elfload *m, unsigned i) {
	const uint8_t *p = (const uint8_t *)m->shdr + i * SHDR_SIZE;
	struct shdr s;
	uint32_t *f = &s.name;
	for (unsigned k = 0; k < 10; k++)
		f[k] = rd32(p + 4 * k);
	return s;
}

static struct sym symbol(const struct elfload *m, unsigned i) {
	const uint8_t *p = (const uint8_t *)m->sym + i * SYM_SIZE;
	return (struct sym){.name = rd32(p), .value = rd32(p + 4), .size = rd32(p + 8),
	        .info = p[12], .other = p[13], .shndx = rd16(p + 14)};
}

static const char *sym_name(const struct elfload *m, const struct sym *s) {
	return s->name < m->strtab_len ? m->strtab + s->name : "";
}

/* A string table entry, or NULL if it doesn't end inside the table. */
static const char *table_string(const char *table, size_t len, uint32_t at) {
	if (at >= len || !memchr(table + at, 0, len - at))
		return NULL;
	return table + at;
}

static bool terminated(const char *p, size_t len) {
	return len == 0 || p[len - 1] == 0;
}

static bool is_record(const char *name, const char *prefix) {
	return strcmp(name, prefix) == 0;
}

static uint32_t align_up(uint32_t v, uint32_t a) {
	return a > 1 ? (v + a - 1) & ~(a - 1) : v;
}

int elfload_parse(struct elfload *m, const void *elf, size_t len) {
	memset(m, 0, sizeof(*m));
	m->elf = elf;
	m->len = len;
	const uint8_t *e = elf;
	if (len < 52 || memcmp(e, "\177ELF", 4) != 0 || e[4] != 1 || e[5] != 1)
		return fail(m, -ENOEXEC, "not a 32-bit little-endian ELF file");
	if (rd16(e + 16) != 1)
		return fail(m, -ENOEXEC, "not a relocatable module (build it with fw89pkg.py)");
	if (rd16(e + 18) != 40)
		return fail(m, -ENOEXEC, "not an ARM module");
	uint32_t shoff = rd32(e + 32);
	unsigned shentsize = rd16(e + 46), shnum = rd16(e + 48), shstrndx = rd16(e + 50);
	if (shentsize != SHDR_SIZE || shnum == 0 || shoff > len || (len - shoff) / SHDR_SIZE < shnum ||
	        shstrndx >= shnum)
		return fail(m, -ENOEXEC, "bad section header table");
	if (shnum > ELFLOAD_MAX_SECTIONS)
		return fail(m, -ENOEXEC, "%u sections, at most %u", shnum, ELFLOAD_MAX_SECTIONS);
	m->shdr = e + shoff;
	m->shnum = shnum;

	struct shdr names = section(m, shstrndx);
	if (names.type != SHT_STRTAB || names.offset > len || len - names.offset < names.size)
		return fail(m, -ENOEXEC, "bad section name table");
	const char *shstr = (const char *)e + names.offset;
	unsigned symtab = 0;
	for (unsigned i = 0; i < shnum; i++) {
		struct shdr s = section(m, i);
		m->region[i] = NOT_PLACED;
		if (s.type != SHT_NOBITS && (s.offset > len || len - s.offset < s.size))
			return fail(m, -ENOEXEC, "section %u is outside the file", i);
		if (s.align & (s.align - 1))
			return fail(m, -ENOEXEC, "section %u: bad alignment", i);
		const char *name = i ? table_string(shstr, names.size, s.name) : "";
		if (!name)
			return fail(m, -ENOEXEC, "section %u: bad name", i);
		if (s.type == SHT_NOBITS && (is_record(name, ".fw89.manifest") ||
		                                   is_record(name, ".fw89.imports") ||
		                                   is_record(name, ".fw89.exports")))
			return fail(m, -ENOEXEC, "%s has no file contents", name);
		const char *data = s.type == SHT_NOBITS ? NULL : (const char *)e + s.offset;
		if (is_record(name, ".fw89.manifest")) {
			m->manifest = data;
			m->manifest_len = s.size;
		} else if (is_record(name, ".fw89.imports")) {
			m->imports = data;
			m->imports_len = s.size;
		} else if (is_record(name, ".fw89.exports")) {
			m->exports = data;
			m->exports_len = s.size;
		} else if (s.type == SHT_SYMTAB) {
			if (symtab)
				return fail(m, -ENOEXEC, "two symbol tables");
			symtab = i;
		} else if (s.type == SHT_RELA) {
			return fail(m, -ENOEXEC, "%s: RELA relocations", name);
		} else if (s.flags & SHF_ALLOC) {
			unsigned r = strncmp(name, ".fw89.hot", 9) == 0 && (name[9] == 0 || name[9] == '.')
			                     ? ELFLOAD_HOT
			             : (s.flags & SHF_WRITE) || s.type == SHT_NOBITS ? ELFLOAD_DATA
			                                                            : ELFLOAD_CODE;
			uint32_t a = s.align ? s.align : 1;
			m->region[i] = (uint8_t)r;
			m->offset[i] = align_up(m->size[r], a);
			if (m->offset[i] < m->size[r] || m->offset[i] > ELFLOAD_REGION_MAX ||
			        s.size > ELFLOAD_REGION_MAX - m->offset[i])
				return fail(m, -ENOEXEC, "section %u overflows its region", i);
			m->size[r] = m->offset[i] + s.size;
			if (r == ELFLOAD_DATA && s.type != SHT_NOBITS)
				m->data_stored = m->size[r];
			if (a > m->align[r])
				m->align[r] = a;
		}
	}
	if (!terminated(m->manifest, m->manifest_len) || !m->manifest_len)
		return fail(m, -ENOEXEC, "no manifest (build it with fw89pkg.py)");
	if (!terminated(m->imports, m->imports_len) || !terminated(m->exports, m->exports_len))
		return fail(m, -ENOEXEC, "bad imports or exports");
	unsigned strings = 0;
	for (size_t i = 0; i < m->imports_len; i++)
		strings += m->imports[i] == 0;
	if (strings % 2)
		return fail(m, -ENOEXEC, "bad imports");
	m->nimports = strings / 2;

	if (!symtab)
		return fail(m, -ENOEXEC, "no symbol table");
	struct shdr st = section(m, symtab);
	if (st.link >= shnum)
		return fail(m, -ENOEXEC, "bad symbol table");
	struct shdr str = section(m, st.link);
	if (str.type != SHT_STRTAB)
		return fail(m, -ENOEXEC, "bad symbol string table");
	m->sym = e + st.offset;
	m->nsym = st.size / SYM_SIZE;
	m->strtab = (const char *)e + str.offset;
	m->strtab_len = str.size;
	if (!terminated(m->strtab, m->strtab_len))
		return fail(m, -ENOEXEC, "bad string table");
	for (unsigned i = 1; i < m->nsym; i++) {
		struct sym s = symbol(m, i);
		if (s.shndx == SHN_COMMON)
			return fail(m, -ENOEXEC, "common symbol %s (link with fw89pkg.py)", sym_name(m, &s));
		if (s.shndx != SHN_UNDEF && s.shndx < SHN_LORESERVE && s.shndx >= shnum)
			return fail(m, -ENOEXEC, "symbol %u: bad section", i);
	}
	for (unsigned i = 0; i < shnum; i++) {
		struct shdr s = section(m, i);
		if (s.type == SHT_REL && (s.link != symtab || s.info >= shnum))
			return fail(m, -ENOEXEC, "relocation section %u: bad links", i);
	}

	m->size[ELFLOAD_CODE] = align_up(m->size[ELFLOAD_CODE], 4);
	if (m->nimports > (ELFLOAD_REGION_MAX - m->size[ELFLOAD_CODE]) / ELFLOAD_VENEER_SIZE)
		return fail(m, -ENOEXEC, "too many import veneers");
	m->veneers = m->size[ELFLOAD_CODE];
	m->size[ELFLOAD_CODE] += m->nimports * ELFLOAD_VENEER_SIZE;
	if (m->align[ELFLOAD_CODE] < 4)
		m->align[ELFLOAD_CODE] = 4;
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++)
		if (!m->align[r])
			m->align[r] = 1;
	return 0;
}

const char *elfload_manifest(const struct elfload *m, const char *key, unsigned index) {
	size_t klen = strlen(key);
	for (const char *p = m->manifest, *end = m->manifest + m->manifest_len; p < end;
	        p += strlen(p) + 1)
		if (strncmp(p, key, klen) == 0 && p[klen] == '=' && index-- == 0)
			return p + klen + 1;
	return NULL;
}

int elfload_version_cmp(const char *a, const char *b) {
	for (int i = 0; i < 3; i++) {
		unsigned long x = strtoul(a, (char **)&a, 10), y = strtoul(b, (char **)&b, 10);
		if (x != y)
			return x < y ? -1 : 1;
		a += *a == '.';
		b += *b == '.';
	}
	return 0;
}

/* Module SDKs and bounds use decimal major.minor, with 16 bits per component.
 * Do not let a permissive sdk-min override the ABI generation in sdk=. */
static bool sdk_number(const char *s, uint32_t *value, bool patch) {
	if (!s)
		return false;
	uint32_t v = 0;
	for (unsigned part = 0; part < 2; part++) {
		if (*s < '0' || *s > '9')
			return false;
		unsigned n = 0;
		do {
			n = 10 * n + (*s++ - '0');
			if (n > UINT16_MAX)
				return false;
		} while (*s >= '0' && *s <= '9');
		v = (v << 16) | n;
		if (!part && *s++ != '.')
			return false;
	}
	*value = v;
	if (patch && *s == '.' && s[1] >= '0' && s[1] <= '9') {
		s++;
		while (*s >= '0' && *s <= '9')
			s++;
	}
	return !*s;
}

bool elfload_sdk_accepts(const char *core, const char *built, const char *low, const char *high) {
	uint32_t current, target, bound;
	return sdk_number(core, &current, true) && sdk_number(built, &target, false) &&
	       (current >> 16) == (target >> 16) &&
	       (!low || (sdk_number(low, &bound, false) && current >= bound)) &&
	       (!high || (sdk_number(high, &bound, false) && current <= bound));
}

int elfload_requires(struct elfload *m, const char *(*version_of)(void *ctx, const char *provider),
        void *ctx) {
	const char *lo = elfload_manifest(m, "sdk-min", 0), *hi = elfload_manifest(m, "sdk-max", 0);
	if (elfload_manifest(m, "sdk", 1) || elfload_manifest(m, "sdk-min", 1) ||
	        elfload_manifest(m, "sdk-max", 1) ||
	        !elfload_sdk_accepts(version_of(ctx, "core"), elfload_manifest(m, "sdk", 0), lo, hi))
		return fail(m, -ENOSYS, "incompatible SDK");
	const char *req;
	for (unsigned i = 0; (req = elfload_manifest(m, "requires", i)); i++) {
		char provider[32];
		const char *ge = strstr(req, ">=");
		size_t n = ge ? (size_t)(ge - req) : strlen(req);
		if (n == 0 || n >= sizeof(provider))
			return fail(m, -ENOEXEC, "bad requires record \"%s\"", req);
		memcpy(provider, req, n);
		provider[n] = 0;
		const char *have = version_of(ctx, provider);
		if (!have)
			return fail(m, -ENOENT, "needs %s, which is not installed", provider);
		if (ge && elfload_version_cmp(have, ge + 2) < 0)
			return fail(m, strcmp(provider, "core") ? -EPROTO : -ENOSYS,
			        "needs %s %s or newer, %s is installed", provider, ge + 2, have);
	}
	return 0;
}

/* The version of structure NAME the module was built with, -1 if its manifest doesn't list it. */
long elfload_abi_version(const char *abi, const char *name) {
	size_t n = strlen(name);
	for (const char *p = abi; p && *p;) {
		const char *colon = strchr(p, ':');
		if (!colon)
			break;
		if ((size_t)(colon - p) == n && strncmp(p, name, n) == 0)
			return strtol(colon + 1, NULL, 10);
		p = strchr(colon, ',');
		p = p ? p + 1 : NULL;
	}
	return -1;
}

struct state {
	struct elfload *m;
	const struct elfload_link *l;
	uint32_t *value;   /* per symbol: run address (Thumb bit included) */
	int16_t *import;   /* per symbol: import index or -1 */
	uint32_t *address; /* per import: its address */
};

static int resolve_imports(struct state *st) {
	struct elfload *m = st->m;
	const struct elfload_link *l = st->l;
	uint8_t *veneer = (uint8_t *)l->dst[ELFLOAD_CODE] + m->veneers;
	const char *next = m->imports;
	for (unsigned i = 0; i < m->nimports; i++) {
		const char *name = next, *provider = name + strlen(name) + 1;
		next = provider + strlen(provider) + 1;
		struct elfload_symbol s = {0};
		int ret = l->resolve(l->ctx, name, provider, &s);
		if (ret == -ENOENT && strcmp(provider, "core"))
			return fail(m, ret, "made for another version of %s, which has no %s", provider, name);
		if (ret == -ENOENT)
			return fail(m, -ENOSYS, "core does not export %s", name);
		if (ret < 0)
			return fail(m, ret, "%s: cannot resolve %s", provider, name);
		for (unsigned b = 0; b < 64 && s.structs >> b; b++) {
			if (!(s.structs >> b & 1))
				continue;
			if (b >= l->abi_count)
				return fail(m, -EPROTO, "%s: unknown structure %u", name, b);
			const struct elfload_abi *a = &l->abi[b];
			long v = elfload_abi_version(elfload_manifest(m, "abi", 0), a->name);
			if (v < a->min || v > a->version)
				return fail(m, v > a->version ? -ENOSYS : -EPROTO,
				        "%s: built with struct %s v%ld, firmware takes v%u-%u",
				        name, a->name, v, a->min, a->version);
		}
		st->address[i] = s.addr;
		wr32(veneer + 8 * i, VENEER_LDR);
		wr32(veneer + 8 * i + 4, s.addr);
		if (l->patch)
			l->patch(l->ctx, i, ELFLOAD_CODE, m->veneers + 8 * i + 4, ELFLOAD_PATCH_ABS, 0);
	}
	return 0;
}

static int symbols(struct state *st) {
	struct elfload *m = st->m;
	for (unsigned i = 1; i < m->nsym; i++) {
		struct sym s = symbol(m, i);
		st->import[i] = -1;
		if (s.shndx == SHN_ABS) {
			st->value[i] = s.value;
		} else if (s.shndx == SHN_UNDEF) {
			const char *name = sym_name(m, &s);
			if ((s.info >> 4) == STB_LOCAL || !*name)
				continue;
			const char *iname = m->imports;
			for (unsigned k = 0; k < m->nimports; k++) {
				if (strcmp(iname, name) == 0) {
					st->import[i] = (int16_t)k;
					break;
				}
				iname += strlen(iname) + 1; /* its provider */
				iname += strlen(iname) + 1;
			}
			if (st->import[i] < 0)
				return fail(m, -ENOENT, "%s has no provider (build with fw89pkg.py)", name);
		} else if (s.shndx < m->shnum && m->region[s.shndx] != NOT_PLACED) {
			unsigned r = m->region[s.shndx];
			st->value[i] = st->l->base[r] + m->offset[s.shndx] + s.value;
		}
	}
	return 0;
}

static int32_t sign_extend(uint32_t v, unsigned bits) {
	uint32_t m = 1u << (bits - 1);
	return (int32_t)((v ^ m) - m);
}

static bool fits(int32_t v, unsigned bits) {
	return v >= -(1 << (bits - 1)) && v < (1 << (bits - 1));
}

static bool is_branch(unsigned type) {
	return type == R_ARM_PC24 || type == R_ARM_CALL || type == R_ARM_JUMP24 ||
	       type == R_ARM_THM_CALL;
}

/* The addend in the unrelocated word. */
static int32_t addend_of(unsigned type, const uint8_t *where) {
	switch (type) {
	case R_ARM_ABS32:
	case R_ARM_TARGET1:
	case R_ARM_REL32:
		return (int32_t)rd32(where);
	case R_ARM_PC24:
	case R_ARM_CALL:
	case R_ARM_JUMP24: {
		uint32_t insn = rd32(where);
		int32_t A = sign_extend(insn & 0xFFFFFF, 24) * 4;
		if ((insn >> 25) == 0x7D)
			A |= (insn >> 23) & 2;
		return A;
	}
	case R_ARM_THM_CALL: {
		uint16_t hi = rd16(where), lo = rd16(where + 2);
		return sign_extend((uint32_t)(hi & 0x7FF) << 12 | (uint32_t)(lo & 0x7FF) << 1, 23);
	}
	default:
		return 0;
	}
}

int elfload_apply(const struct elfload_reloc *r, void *where_, uint32_t P, uint32_t S,
        uint32_t veneer) {
	uint8_t *where = where_;
	int32_t A = r->addend;
	bool thumb = r->thumb;
	switch (r->type) {
	case R_ARM_NONE:
	case R_ARM_V4BX:
		return 0;
	case R_ARM_ABS32:
	case R_ARM_TARGET1:
		wr32(where, S + (uint32_t)A);
		return 0;
	case R_ARM_REL32:
		wr32(where, S + (uint32_t)A - P);
		return 0;
	case R_ARM_PC24:
	case R_ARM_CALL:
	case R_ARM_JUMP24: {
		uint32_t insn = rd32(where);
		bool blx = (insn >> 25) == 0x7D;
		bool bl = (insn & 0xFF000000) == 0xEB000000;
		/* Only an unconditional BL becomes a BLX to Thumb code; B and BLcc take the veneer. */
		bool can_blx = r->type != R_ARM_JUMP24 && (bl || blx);
		int32_t v = (int32_t)((S & ~1u) + (uint32_t)A - P);
		if (((thumb && !can_blx) || !fits(v, 26)) && veneer) {
			v = (int32_t)(veneer + (uint32_t)A - P);
			thumb = false;
		}
		if (!fits(v, 26))
			return -ERANGE;
		if (thumb) {
			if (!can_blx)
				return -ENOEXEC;
			insn = 0xFA000000 | ((uint32_t)v & 2) << 23 | (((uint32_t)v >> 2) & 0xFFFFFF);
		} else {
			if (v & 3)
				return -ENOEXEC;
			if (blx)
				insn = 0xEB000000;
			insn = (insn & 0xFF000000) | (((uint32_t)v >> 2) & 0xFFFFFF);
		}
		wr32(where, insn);
		return 0;
	}
	case R_ARM_THM_CALL: {
		bool to_arm = !thumb;
		uint32_t T = S & ~1u;
		int32_t v = to_arm ? (int32_t)(T + (uint32_t)A - (P & ~3u)) : (int32_t)(T + (uint32_t)A - P);
		if (!fits(v, 23) && veneer) {
			to_arm = true;
			v = (int32_t)(veneer + (uint32_t)A - (P & ~3u));
		}
		if (!fits(v, 23))
			return -ERANGE;
		if (to_arm && (v & 3))
			return -ENOEXEC;
		uint16_t hi = (uint16_t)(0xF000 | (((uint32_t)v >> 12) & 0x7FF));
		uint16_t lo = (uint16_t)((to_arm ? 0xE800 : 0xF800) | (((uint32_t)v >> 1) & 0x7FF));
		wr16(where, hi);
		wr16(where + 2, lo);
		return 0;
	}
	default:
		return -ENOEXEC;
	}
}

static int relocate(struct state *st, unsigned target, uint32_t off, unsigned type, unsigned si) {
	struct elfload *m = st->m;
	const struct elfload_link *l = st->l;
	struct shdr t = section(m, target);
	if (si >= m->nsym)
		return fail(m, -ENOEXEC, "relocation with a bad symbol");
	if (off > t.size || t.size - off < 4 || t.type == SHT_NOBITS)
		return fail(m, -ENOEXEC, "relocation outside its section");
	struct sym s = symbol(m, si);
	const char *name = sym_name(m, &s);
	switch (type) {
	case R_ARM_NONE:
	case R_ARM_V4BX:
	case R_ARM_ABS32:
	case R_ARM_TARGET1:
	case R_ARM_REL32:
	case R_ARM_PC24:
	case R_ARM_CALL:
	case R_ARM_JUMP24:
	case R_ARM_THM_CALL:
		break;
	default:
		return fail(m, -ENOEXEC, "relocation type %u against %s is not supported", type,
		        *name ? name : "a section");
	}
	unsigned r = m->region[target];
	uint8_t *where = (uint8_t *)l->dst[r] + m->offset[target] + off;
	uint32_t P = l->base[r] + m->offset[target] + off;
	int imp = st->import[si];
	struct elfload_reloc rel = {.region = (uint8_t)r,
	        .type = (uint8_t)type,
	        .import = imp,
	        .offset = m->offset[target] + off,
	        .addend = addend_of(type, where)};
	if (type == R_ARM_THM_CALL)
		rel.was_blx = (rd16(where + 2) & 0xF800) == 0xE800;
	else if (is_branch(type))
		rel.was_blx = (rd32(where) >> 25) == 0x7D;
	uint32_t S, veneer = 0;
	if (imp >= 0) {
		S = st->address[imp];
		veneer = l->base[ELFLOAD_CODE] + m->veneers + 8 * (unsigned)imp;
		/* RAM code calls through the veneer, which is ARM code. */
		if (is_branch(type) && !l->direct)
			S = veneer;
		rel.thumb = (S & 1) != 0;
	} else {
		S = st->value[si];
		rel.thumb = (s.info & 15) == STT_FUNC && (S & 1);
		if (s.shndx == SHN_ABS || s.shndx >= m->shnum || m->region[s.shndx] == NOT_PLACED) {
			rel.target_region = ELFLOAD_ABSOLUTE;
			rel.target = S;
		} else {
			rel.target_region = m->region[s.shndx];
			rel.target = S - l->base[rel.target_region];
		}
	}
	if (imp >= 0 && l->patch && !is_branch(type))
		l->patch(l->ctx, (unsigned)imp, r, rel.offset,
		        type == R_ARM_REL32 ? ELFLOAD_PATCH_REL : ELFLOAD_PATCH_ABS, rel.addend);
	if (l->reloc)
		l->reloc(l->ctx, &rel);
	int ret = elfload_apply(&rel, where, P, S, imp >= 0 ? veneer : 0);
	if (ret == -ERANGE)
		return fail(m, ret, "%sbranch to %s out of range", type == R_ARM_THM_CALL ? "Thumb " : "",
		        name);
	if (ret)
		return fail(m, ret, "%s: B or a conditional BL to Thumb code, or a misaligned target",
		        name);
	return 0;
}

int elfload_link(struct elfload *m, const struct elfload_link *l) {
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
		uint32_t n = r == ELFLOAD_DATA && l->no_bss ? m->data_stored : m->size[r];
		if (n)
			memset(l->dst[r], 0, n);
	}
	for (unsigned i = 0; i < m->shnum; i++) {
		struct shdr s = section(m, i);
		if (m->region[i] != NOT_PLACED && s.type != SHT_NOBITS)
			memcpy((uint8_t *)l->dst[m->region[i]] + m->offset[i], m->elf + s.offset, s.size);
	}
	struct state st = {.m = m, .l = l};
	st.value = calloc(m->nsym ? m->nsym : 1, sizeof(*st.value));
	st.import = calloc(m->nsym ? m->nsym : 1, sizeof(*st.import));
	st.address = calloc(m->nimports ? m->nimports : 1, sizeof(*st.address));
	int ret = 0;
	if (!st.value || !st.import || !st.address)
		ret = fail(m, -ENOMEM, "out of memory");
	if (!ret)
		ret = resolve_imports(&st);
	if (!ret)
		ret = symbols(&st);
	for (unsigned i = 0; !ret && i < m->shnum; i++) {
		struct shdr s = section(m, i);
		if (s.type != SHT_REL || m->region[s.info] == NOT_PLACED)
			continue;
		const uint8_t *rel = m->elf + s.offset;
		for (uint32_t k = 0; !ret && k < s.size / REL_SIZE; k++) {
			uint32_t info = rd32(rel + REL_SIZE * k + 4);
			ret = relocate(&st, s.info, rd32(rel + REL_SIZE * k), info & 0xFF, info >> 8);
		}
	}
	free(st.value);
	free(st.import);
	free(st.address);
	return ret;
}

uint32_t elfload_lookup(
        const struct elfload *m, const uint32_t base[ELFLOAD_REGIONS], const char *name) {
	for (unsigned i = 1; i < m->nsym; i++) {
		struct sym s = symbol(m, i);
		if ((s.info >> 4) == STB_LOCAL || s.shndx == SHN_UNDEF || s.shndx >= m->shnum ||
		        m->region[s.shndx] == NOT_PLACED || strcmp(sym_name(m, &s), name) != 0)
			continue;
		return base[m->region[s.shndx]] + m->offset[s.shndx] + s.value;
	}
	return 0;
}
