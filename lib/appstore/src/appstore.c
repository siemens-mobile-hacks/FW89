/* SPDX-License-Identifier: MIT */
/* The apps store (appstore/appstore.h, D111). */
#include "appstore/appstore.h"
#include "appstore/release.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "record.h"
#include "relocs.h"

static int fail(struct appstore *s, int err, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s->error, sizeof(s->error), fmt, ap);
	va_end(ap);
	return err;
}

/* By table: a record's body is megabytes, and the bitwise loop took seconds on the phone. */
uint32_t appstore_crc32(uint32_t crc, const void *p, size_t len) {
	/* Eight reflected CRC-32 steps per byte (polynomial 0xEDB88320). Keep the table in
	 * ROM so concurrent readers never see a partially initialized table. */
	static const uint32_t table[256] = {
	        0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu, 0x076DC419u, 0x706AF48Fu,
	        0xE963A535u, 0x9E6495A3u, 0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u,
	        0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u, 0x1DB71064u, 0x6AB020F2u,
	        0xF3B97148u, 0x84BE41DEu, 0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
	        0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu, 0x14015C4Fu, 0x63066CD9u,
	        0xFA0F3D63u, 0x8D080DF5u, 0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u,
	        0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu, 0x35B5A8FAu, 0x42B2986Cu,
	        0xDBBBC9D6u, 0xACBCF940u, 0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
	        0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u, 0x21B4F4B5u, 0x56B3C423u,
	        0xCFBA9599u, 0xB8BDA50Fu, 0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u,
	        0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du, 0x76DC4190u, 0x01DB7106u,
	        0x98D220BCu, 0xEFD5102Au, 0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
	        0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u, 0x7F6A0DBBu, 0x086D3D2Du,
	        0x91646C97u, 0xE6635C01u, 0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu,
	        0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u, 0x65B0D9C6u, 0x12B7E950u,
	        0x8BBEB8EAu, 0xFCB9887Cu, 0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
	        0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u, 0x4ADFA541u, 0x3DD895D7u,
	        0xA4D1C46Du, 0xD3D6F4FBu, 0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u,
	        0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u, 0x5005713Cu, 0x270241AAu,
	        0xBE0B1010u, 0xC90C2086u, 0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
	        0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u, 0x59B33D17u, 0x2EB40D81u,
	        0xB7BD5C3Bu, 0xC0BA6CADu, 0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au,
	        0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u, 0xE3630B12u, 0x94643B84u,
	        0x0D6D6A3Eu, 0x7A6A5AA8u, 0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
	        0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu, 0xF762575Du, 0x806567CBu,
	        0x196C3671u, 0x6E6B06E7u, 0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu,
	        0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u, 0xD6D6A3E8u, 0xA1D1937Eu,
	        0x38D8C2C4u, 0x4FDFF252u, 0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
	        0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u, 0xDF60EFC3u, 0xA867DF55u,
	        0x316E8EEFu, 0x4669BE79u, 0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u,
	        0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu, 0xC5BA3BBEu, 0xB2BD0B28u,
	        0x2BB45A92u, 0x5CB36A04u, 0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
	        0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au, 0x9C0906A9u, 0xEB0E363Fu,
	        0x72076785u, 0x05005713u, 0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u,
	        0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u, 0x86D3D2D4u, 0xF1D4E242u,
	        0x68DDB3F8u, 0x1FDA836Eu, 0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
	        0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu, 0x8F659EFFu, 0xF862AE69u,
	        0x616BFFD3u, 0x166CCF45u, 0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u,
	        0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu, 0xAED16A4Au, 0xD9D65ADCu,
	        0x40DF0B66u, 0x37D83BF0u, 0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
	        0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u, 0xBAD03605u, 0xCDD70693u,
	        0x54DE5729u, 0x23D967BFu, 0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u,
	        0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du,
	};
	const uint8_t *b = p;
	crc = ~crc;
	while (len--)
		crc = table[(crc ^ *b++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

static size_t bounded_len(const char *p, size_t max) {
	size_t n = 0;
	while (n < max && p[n])
		n++;
	return n;
}

static uint32_t up(uint32_t v, uint32_t a) {
	return (v + a - 1) & ~(a - 1);
}

static uint32_t rd32(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static const uint8_t *at(const struct appstore *s, uint32_t addr) {
	return s->f.map(s->f.ctx, addr);
}

static int span_of(const struct appstore *s, uint32_t addr) {
	for (unsigned i = 0; i < s->f.nspans; i++)
		if (addr >= s->f.span[i].start && addr - s->f.span[i].start < s->f.span[i].size)
			return (int)i;
	return -1;
}

/* A store in memory (appstore_env.grab): no spans, each record in a block of its own. */
static bool in_memory(const struct appstore *s) {
	return s->e.grab != NULL;
}

static bool readonly_at(const struct appstore *s, uint32_t addr) {
	if (in_memory(s))
		return false;
	int k = span_of(s, addr);
	return k < 0 || s->f.span[k].readonly;
}

static void worked(struct appstore *s, uint32_t erased, uint32_t programmed) {
	struct appstore_work *w = &s->work;
	w->erased += erased;
	w->programmed += programmed;
	if (w->erases < w->erased)
		w->erases = w->erased;
	if (w->bytes < w->programmed)
		w->bytes = w->programmed;
	if (s->e.progress)
		s->e.progress(s->e.ctx, w);
}

static void step(struct appstore *s, int st) {
	if (s->e.step)
		s->e.step(s->e.ctx, st);
}

/* allocate() found room for SIZE bytes after ERASES erases. */
static void expect(struct appstore *s, unsigned erases, uint32_t size) {
	s->work.erases += erases;
	s->work.bytes += size;
}

static int program(struct appstore *s, uint32_t addr, const void *src, size_t len) {
	if (readonly_at(s, addr))
		return -EROFS;
	if (s->torn)
		return -EIO;
	s->writes++;
	int ret = s->f.program(s->f.ctx, addr, src, len);
	worked(s, 0, (uint32_t)len);
	return ret;
}

/* The number of the erase block with ADDR, over all spans. */
static uint32_t block_index(const struct appstore *s, uint32_t addr) {
	uint32_t n = 0;
	int k = span_of(s, addr);
	for (int i = 0; i < k; i++)
		n += s->f.span[i].size / s->f.span[i].block;
	return k < 0 ? APPSTORE_MAX_BLOCKS : n + (addr - s->f.span[k].start) / s->f.span[k].block;
}

static bool whole(const struct appstore *s, uint32_t addr) {
	uint32_t b = block_index(s, addr);
	return b < APPSTORE_MAX_BLOCKS && s->whole[b / 8] >> b % 8 & 1;
}

static void set_whole(struct appstore *s, uint32_t addr, bool on) {
	uint32_t b = block_index(s, addr);
	if (b < APPSTORE_MAX_BLOCKS)
		s->whole[b / 8] = (uint8_t)((s->whole[b / 8] & ~(1u << b % 8)) | (unsigned)on << b % 8);
}

static int erase(struct appstore *s, uint32_t addr) {
	if (readonly_at(s, addr))
		return -EROFS;
	if (s->torn)
		return -EIO;
	s->writes++;
	if (s->e.erasing)
		s->e.erasing(s->e.ctx);
	set_whole(s, addr, false);
	int ret = s->f.erase(s->f.ctx, addr);
	set_whole(s, addr, !ret);
	worked(s, 1, 0);
	return ret;
}

static const struct hdr *hdr_at(const struct appstore *s, uint32_t addr) {
	return (const struct hdr *)(const void *)at(s, addr + HDR_OFF);
}

static const struct hdr *hdr_of(const struct appstore *s, const struct appstore_module *m) {
	return hdr_at(s, m->addr);
}

static bool committed(const struct appstore *s, uint32_t addr) {
	return rd32(at(s, addr + COMMIT_OFF)) == 0;
}

static bool dead(const struct appstore *s, uint32_t addr) {
	return rd32(at(s, addr + DEAD_OFF)) != ERASED;
}

/* A read-only span's record isn't marked: a newer copy or a tombstone hides it. */
static int mark_dead(struct appstore *s, struct appstore_module *m) {
	static const uint32_t zero = 0;
	if (readonly_at(s, m->addr))
		return 0;
	return program(s, m->addr + DEAD_OFF, &zero, 4);
}

static const char *state_names[] = {"ready", "waiting", "needs rebuild", "stale"};

const char *appstore_state_name(int state) {
	return state >= 0 && state < 4 ? state_names[state] : "?";
}

/* --- Reading records -------------------------------------------------------------------------- */

static bool header_ok(const struct appstore *s, uint32_t addr, uint32_t span_end) {
	const struct hdr *h = hdr_at(s, addr);
	if (memcmp(h->magic, MAGIC, 8) != 0)
		return false;
	if (appstore_crc32(0, h, offsetof(struct hdr, header_crc)) != h->header_crc)
		return false;
	return h->size >= APPSTORE_PAGE && h->size % APPSTORE_PAGE == 0 && h->size <= span_end - addr &&
	       h->used <= h->size && h->used >= META_OFF;
}

static bool in_record(const struct hdr *h, uint32_t off, uint32_t len) {
	return off >= META_OFF && off <= h->used && len <= h->used - off;
}

static bool sane(const struct hdr *h) {
	return h->kind >= 1 && h->kind <= APPSTORE_TOMBSTONE && in_record(h, h->strings_off, h->strings_len) &&
	       in_record(h, h->manifest_off, h->manifest_len) &&
	       in_record(h, h->code_off, h->code_size) && in_record(h, h->hot_off, h->hot_size) &&
	       h->data_init <= h->data_size && in_record(h, h->data_off, h->data_init) &&
	       in_record(h, h->relocs_off, h->relocs_len) &&
	       in_record(h, h->imports_off, h->imports_len) &&
	       h->nexports <= h->used / sizeof(struct sexport) &&
	       in_record(h, h->exports_off, h->nexports * (uint32_t)sizeof(struct sexport)) &&
	       h->nproviders <= PROVIDERS &&
	       in_record(h, h->providers_off, h->nproviders * (uint32_t)sizeof(struct sprovider)) &&
	       h->res_count <= h->used / sizeof(struct sres) &&
	       (!h->res_count || in_record(h, h->res_off, h->res_count * (uint32_t)sizeof(struct sres))) &&
	       h->veneers + 8 * h->nimports <= h->code_size && h->strings_len >= 3 &&
	       h->entry_region < ELFLOAD_REGIONS;
}

/* The first of STRUCTS that a module with manifest list ABI was built with another version of than
 * the core takes, or NULL. */
static const char *struct_refused(const struct appstore *s, const char *abi, uint64_t structs) {
	for (unsigned bit = 0; bit < 64 && structs >> bit; bit++) {
		if (!(structs >> bit & 1) || bit >= s->e.abi_count)
			continue;
		long v = elfload_abi_version(abi, s->e.abi[bit].name);
		if (v < s->e.abi[bit].min || v > s->e.abi[bit].version)
			return s->e.abi[bit].name;
	}
	return NULL;
}

/* Whether library P of store IN, which was installed again since M was linked, still has every
 * export M takes from it where M calls it: the addresses are in M's veneers. */
static bool library_stayed(const struct appstore *s, const struct appstore_module *m,
        const struct appstore *in, const struct appstore_module *p) {
	const struct hdr *h = hdr_of(s, m);
	const char *imp = (const char *)at(s, m->addr + h->imports_off);
	const uint8_t *veneer = at(s, m->code + h->veneers);
	for (uint32_t k = 0; k < h->nimports; k++) {
		const char *name = imp, *provider = imp + strlen(imp) + 1;
		imp = provider + strlen(provider) + 1;
		uint32_t addr;
		if (!strcmp(provider, p->name) &&
		        (appstore_export(in, p, name, &addr) || rd32(veneer + 8 * k + 4) != addr))
			return false;
	}
	return true;
}

static bool sdk_accepts(const char *sdk, const struct appstore_module *m) {
	if (m->kind == APPSTORE_RESOURCES)
		return true;
	const char *launcher = appstore_manifest(m, "launcher", 0);
	if (launcher && (strcmp(launcher, "1") || appstore_manifest(m, "launcher", 1) ||
	                        m->kind != APPSTORE_UI || !appstore_manifest(m, "entry", 0) ||
	                        !*appstore_manifest(m, "entry", 0)))
		return false;
	return !appstore_manifest(m, "sdk", 1) && !appstore_manifest(m, "sdk-min", 1) &&
	       !appstore_manifest(m, "sdk-max", 1) &&
	       elfload_sdk_accepts(sdk, appstore_manifest(m, "sdk", 0),
	               appstore_manifest(m, "sdk-min", 0), appstore_manifest(m, "sdk-max", 0));
}

/* Whether the core differs from what M is linked against, import by import: the addresses are in
 * its veneers. */
static bool core_moved(const struct appstore *s, const struct appstore_module *m) {
	const struct hdr *h = hdr_of(s, m);
	const char *imp = (const char *)at(s, m->addr + h->imports_off);
	const uint8_t *veneer = at(s, m->code + h->veneers);
	const char *abi = appstore_manifest(m, "abi", 0);
	int kind = (int)h->kind | (appstore_manifest(m, "firmware", 0) ? APPSTORE_FIRMWARE : 0);
	for (uint32_t k = 0; k < h->nimports; k++) {
		const char *name = imp, *provider = imp + strlen(imp) + 1;
		imp = provider + strlen(provider) + 1;
		if (strcmp(provider, "core") != 0)
			continue;
		struct elfload_symbol sym = {0};
		if (s->e.resolve_core(s->e.ctx, name, kind, &sym) || rd32(veneer + 8 * k + 4) != sym.addr ||
		        struct_refused(s, abi, sym.structs))
			return true;
	}
	return false;
}

static void fill(struct appstore *s, struct appstore_module *m, uint32_t addr) {
	const struct hdr *h = hdr_at(s, addr);
	memset(m, 0, sizeof(*m));
	m->addr = addr;
	m->size = h->size;
	m->seq = h->seq;
	m->stamp = h->stamp;
	m->managed = h->managed == 1;
	memcpy(m->receipt, h->receipt, 16);
	m->kind = (uint8_t)h->kind;
	m->buried = (uint8_t)h->buried;
	m->relocs = h->relocs_len;
	m->body_crc = h->body_crc;
	const char *str = (const char *)at(s, addr + h->strings_off);
	m->name = str;
	m->version = str + bounded_len(str, h->strings_len) + 1;
	m->bundle = m->version + strlen(m->version) + 1;
	m->manifest = (const char *)at(s, addr + h->manifest_off);
	m->manifest_len = h->manifest_len;
	m->code = addr + h->code_off;
	m->code_size = h->code_size;
	m->hot = addr + h->hot_off;
	m->hot_va = h->hot_va;
	m->hot_size = h->hot_size;
	m->data = addr + h->data_off;
	m->data_init = h->data_init;
	m->data_va = h->data_va;
	m->data_size = h->data_size;
	m->stack = h->stack;
	m->res = addr + h->res_off;
	m->res_count = h->res_count;
	if (h->entry_off != ERASED) {
		uint32_t base = h->entry_region == ELFLOAD_CODE  ? m->code
		              : h->entry_region == ELFLOAD_HOT ? m->hot_va
		                                                 : m->data_va;
		m->entry = base + h->entry_off;
		m->thumb_entry = h->entry_off & 1;
	}
	m->core_moved = m->kind != APPSTORE_RESOURCES && sdk_accepts(s->e.core_version, m) && core_moved(s, m);
}

/* Strings in a record are NUL-terminated within strings_len: checked when it is read. */
static bool strings_ok(const struct appstore *s, uint32_t addr) {
	const struct hdr *h = hdr_at(s, addr);
	const char *p = (const char *)at(s, addr + h->strings_off);
	unsigned nul = 0;
	for (uint32_t i = 0; i < h->strings_len; i++)
		nul += p[i] == 0;
	const char *mf = (const char *)at(s, addr + h->manifest_off);
	return nul >= 3 && p[h->strings_len - 1] == 0 && bounded_len(p, h->strings_len) <= APPSTORE_NAME_MAX &&
	       (h->manifest_len == 0 || mf[h->manifest_len - 1] == 0) &&
	       (h->imports_len == 0 || at(s, addr + h->imports_off)[h->imports_len - 1] == 0);
}

const char *appstore_manifest(const struct appstore_module *m, const char *key, unsigned index) {
	size_t klen = strlen(key);
	for (const char *p = m->manifest, *end = m->manifest + m->manifest_len; p < end;
	        p += strlen(p) + 1)
		if (strncmp(p, key, klen) == 0 && p[klen] == '=' && index-- == 0)
			return p + klen + 1;
	return NULL;
}

const char *appstore_title(const char *mf, size_t len) {
	for (const char *p = mf, *end = mf + len; p && p < end; p += strlen(p) + 1)
		if (!strncmp(p, "title=", 6) && p[6])
			return p + 6;
	return NULL;
}

static bool is_resources(const struct appstore_module *m) {
	return (m->kind == APPSTORE_TOMBSTONE ? m->buried : m->kind) == APPSTORE_RESOURCES;
}

static bool same_identity(const struct appstore_module *a, const struct appstore_module *b) {
	return is_resources(a) == is_resources(b) && strcmp(a->name, b->name) == 0;
}

/* --- Dependencies ----------------------------------------------------------------------------- */

static struct appstore_module *live_named(struct appstore *s, const char *name, bool library) {
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && s->rec[i].kind != APPSTORE_RESOURCES &&
		        (!library || s->rec[i].kind == APPSTORE_LIBRARY) && !strcmp(s->rec[i].name, name))
			return &s->rec[i];
	return NULL;
}

/* Library NAME as a module of S links to it: S's own, else its outer stores'. *IN: whose it is. */
static struct appstore_module *provider_named(struct appstore *s, const char *name,
        struct appstore **in) {
	for (; s; s = s->e.outer) {
		struct appstore_module *p = live_named(s, name, true);
		if (p) {
			if (in)
				*in = s;
			return p;
		}
	}
	return NULL;
}

/* "requires=provider>=version" records of a manifest: the I-th provider and minimum. */
static bool requirement(const char *manifest, uint32_t len, unsigned i, char *provider,
        char *min) {
	struct appstore_module tmp = {.manifest = manifest, .manifest_len = len};
	const char *req = appstore_manifest(&tmp, "requires", i);
	if (!req)
		return false;
	const char *ge = strstr(req, ">=");
	size_t n = ge ? (size_t)(ge - req) : strlen(req);
	if (n > APPSTORE_NAME_MAX)
		n = APPSTORE_NAME_MAX;
	memcpy(provider, req, n);
	provider[n] = 0;
	snprintf(min, 16, "%s", ge ? ge + 2 : "");
	return true;
}

/* A provider the manifest needs that isn't there in a new enough version, or NULL. */
static const char *missing_provider(struct appstore *s, const char *manifest, uint32_t len,
        char *buf) {
	char min[16];
	for (unsigned i = 0; requirement(manifest, len, i, buf, min); i++) {
		const char *have;
		if (!strcmp(buf, "core")) {
			have = s->e.core_version;
		} else {
			struct appstore_module *p = provider_named(s, buf, NULL);
			have = p && (p->state == APPSTORE_READY || p->state == APPSTORE_STALE) ? p->version
			                                                                       : NULL;
		}
		if (!have || (min[0] && elfload_version_cmp(have, min) < 0))
			return buf;
	}
	return NULL;
}

static unsigned providers_of(const struct appstore *s, const struct appstore_module *m,
        const struct sprovider **out) {
	const struct hdr *h = hdr_of(s, m);
	*out = (const struct sprovider *)(const void *)at(s, m->addr + h->providers_off);
	return h->nproviders;
}

static bool depends_on(struct appstore *s, const struct appstore_module *m, const char *name,
        unsigned depth) {
	char provider[NAME_FIELD], min[16];
	if (depth > APPSTORE_MAX)
		return true;
	for (unsigned i = 0; requirement(m->manifest, m->manifest_len, i, provider, min); i++) {
		if (!strcmp(provider, name))
			return true;
		struct appstore *in;
		struct appstore_module *p = provider_named(s, provider, &in);
		if (p && depends_on(in, p, name, depth + 1))
			return true;
	}
	return false;
}

/* Works out every live module's state, providers first (repeats until nothing changes). */
static void compute_states(struct appstore *s) {
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i])
			s->rec[i].state = s->rec[i].broken ? APPSTORE_REBUILD : APPSTORE_READY;
	for (unsigned pass = 0; pass < APPSTORE_MAX; pass++) {
		bool changed = false;
		for (unsigned i = 0; i < s->n; i++) {
			struct appstore_module *m = &s->rec[i];
			if (!s->live[i] || m->kind == APPSTORE_RESOURCES || m->state == APPSTORE_REBUILD)
				continue;
			const struct hdr *h = hdr_of(s, m);
			uint8_t st = APPSTORE_READY;
			char buf[NAME_FIELD];
			const char *gone = missing_provider(s, m->manifest, m->manifest_len, buf);
			if (!sdk_accepts(s->e.core_version, m)) {
				st = APPSTORE_REBUILD;
				snprintf(m->missing, sizeof(m->missing), "SDK");
			} else if (gone) {
				st = APPSTORE_WAITING;
				snprintf(m->missing, sizeof(m->missing), "%s", gone);
			} else if (m->unfinished || h->core_id != s->e.core_id || m->core_moved) {
				st = APPSTORE_STALE;
			} else {
				const struct sprovider *pv;
				unsigned np = providers_of(s, m, &pv);
				for (unsigned k = 0; k < np; k++) {
					char name[NAME_FIELD];
					memcpy(name, pv[k].name, NAME_FIELD);
					name[APPSTORE_NAME_MAX] = 0;
					struct appstore *in;
					struct appstore_module *p = provider_named(s, name, &in);
					if (!p || p->state != APPSTORE_READY) {
						st = APPSTORE_STALE;
					} else if ((p->seq != pv[k].seq || p->stamp != m->stamp) && p->seq != m->stayed) {
						/* Another apps file may have used the same number for another copy. */
						if (library_stayed(s, m, in, p))
							m->stayed = p->seq;
						else
							st = APPSTORE_STALE;
					}
				}
			}
			if (st != m->state) {
				m->state = st;
				if (st != APPSTORE_WAITING)
					m->missing[0] = 0;
				changed = true;
			}
		}
		if (!changed)
			break;
	}
}

/* --- Mount ------------------------------------------------------------------------------------ */

static bool body_ok(struct appstore *s, uint32_t addr, const struct hdr *h) {
	if (s->e.known && s->e.known(s->e.ctx, addr, h->seq, h->body_crc))
		return true;
	s->summed++;
	return appstore_crc32(0, at(s, addr + META_OFF), h->used - META_OFF) == h->body_crc;
}

static int scan(struct appstore *s) {
	s->n = 0;
	s->next_seq = 1;
	uint32_t newest[2] = {0}, stamp[2] = {0}; /* below flashed_to, and of the whole area */
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *sp = &s->f.span[k];
		uint32_t end = sp->start + sp->size;
		for (uint32_t a = sp->start; a < end;) {
			if (!header_ok(s, a, end)) {
				a += APPSTORE_PAGE;
				continue;
			}
			const struct hdr *h = hdr_at(s, a);
			if (h->seq >= s->next_seq)
				s->next_seq = h->seq + 1;
			for (unsigned w = 0; committed(s, a) && w < 2; w++)
				if (h->seq >= newest[w] && (w || a < s->f.flashed_to)) {
					newest[w] = h->seq;
					stamp[w] = h->stamp;
				}
			/* Only live records own all their pages. A block under a retired record
			 * may already contain another module. space_init checks erased pages directly. */
			if (!committed(s, a) || dead(s, a) || !sane(h) || !strings_ok(s, a) ||
			        (a != s->unfinished && !body_ok(s, a, h))) {
				a += APPSTORE_PAGE;
				continue;
			}
			if (s->n == APPSTORE_MAX)
				return fail(s, -ENOSPC, "more than %d records", APPSTORE_MAX);
			fill(s, &s->rec[s->n], a);
			s->rec[s->n].unfinished = a == s->unfinished;
			s->live[s->n++] = 1;
			a += h->size;
		}
	}
	s->stamp = newest[0] ? stamp[0] : stamp[1];
	return 0;
}

/* Which of two copies is the later: the one with the present apps file's stamp, else by number. */
static bool older(const struct appstore *s, const struct appstore_module *a,
        const struct appstore_module *b) {
	bool now_a = a->stamp == s->stamp, now_b = b->stamp == s->stamp;
	return now_a == now_b ? a->seq < b->seq : now_b;
}

static int settle(struct appstore *s) {
	/* The newest of one name wins; an older live copy is a move, relink or install that a
	 * power cut interrupted after its commit, or one in a read-only span. */
	bool hides_ro[APPSTORE_MAX] = {0};
	for (unsigned i = 0; i < s->n; i++) {
		for (unsigned j = 0; s->live[i] && j < s->n; j++) {
			if (i == j || !s->live[j] || !same_identity(&s->rec[i], &s->rec[j]))
				continue;
			bool i_old = older(s, &s->rec[i], &s->rec[j]);
			unsigned old = i_old ? i : j, young = i_old ? j : i;
			int ret = mark_dead(s, &s->rec[old]);
			if (ret)
				return fail(s, ret, "can't retire an old copy of %s", s->rec[old].name);
			s->live[old] = 0;
			hides_ro[young] |= hides_ro[old] || readonly_at(s, s->rec[old].addr);
		}
	}
	/* A tombstone that won is kept while it hides a read-only copy, else it has done its work. */
	for (unsigned i = 0; i < s->n; i++) {
		s->tomb[i] = 0;
		if (!s->live[i] || s->rec[i].kind != APPSTORE_TOMBSTONE)
			continue;
		s->live[i] = 0;
		if (hides_ro[i])
			s->tomb[i] = 1;
		else if (mark_dead(s, &s->rec[i]))
			return fail(s, -EIO, "can't retire a tombstone of %s", s->rec[i].name);
	}
	compute_states(s);
	return 0;
}

static int resume(struct appstore *s);

int appstore_mount(struct appstore *s, const struct appstore_flash *f,
        const struct appstore_env *e, bool relink) {
	memset(s, 0, sizeof(*s));
	s->f = *f;
	s->e = *e;
	for (unsigned k = 0; k < f->nspans; k++)
		if (!f->span[k].block || f->span[k].block % APPSTORE_PAGE || f->span[k].start % f->span[k].block ||
		        f->span[k].size % f->span[k].block)
			return fail(s, -EINVAL, "span %u is not in whole blocks", k);
	int ret = resume(s);
	if (!ret)
		ret = scan(s);
	/* Only blocks without a live record are erased, and none is programmed whose erase may have
	 * been cut: under a live record it completed. */
	for (unsigned i = 0; i < s->n && !in_memory(s); i++)
		for (uint32_t a = s->rec[i].addr; a < s->rec[i].addr + s->rec[i].size; a += APPSTORE_PAGE)
			set_whole(s, a, true);
	/* Apart from the outer stores' numbers: a provider is recognised by its own. */
	if (in_memory(s)) {
		s->next_seq = 0x80000000u;
		s->stamp = s->e.outer ? s->e.outer->stamp : 0;
	}
	if (!ret)
		ret = settle(s);
	/* A module that can't be relinked keeps its state (waiting, needs rebuild); the rest mount. */
	if (!ret && relink)
		appstore_relink(s);
	return ret;
}

/* --- Space ------------------------------------------------------------------------------------ */

#define NO_END 0xFFFFFFFFu

struct space {
	unsigned pages;
	uint8_t *status; /* per page of all spans in order */
	uint32_t *page_addr;
};

static bool page_erased(const struct appstore *s, uint32_t addr) {
	const uint32_t *p = (const uint32_t *)(const void *)at(s, addr);
	for (uint32_t i = 0; i < APPSTORE_PAGE / 4; i += 8)
		if ((p[i] & p[i + 1] & p[i + 2] & p[i + 3] & p[i + 4] & p[i + 5] & p[i + 6] & p[i + 7]) !=
		        ERASED)
			return false;
	return true;
}

static unsigned page_index(const struct space *sp, uint32_t addr);

/* A power cut late in an erase leaves cells that read FF and fail later (doc/hw/nor-flash.md fact
 * 38). The free pages of a block count as used, so that it is erased first, unless its erase is
 * known to have completed: whole(), or the chip's blank check of a block that reads all FF. */
static void doubt_blocks(struct appstore *s, struct space *sp) {
	unsigned p = 0;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		unsigned per = span->block / APPSTORE_PAGE;
		for (uint32_t b = span->start; b < span->start + span->size; b += span->block, p += per) {
			unsigned nfree = 0;
			bool live = false;
			for (unsigned q = p; q < p + per; q++) {
				nfree += sp->status[q] == PAGE_FREE;
				live |= sp->status[q] == PAGE_LIVE;
			}
			if (span->readonly || live || !nfree || whole(s, b))
				continue;
			if (nfree == per && s->f.blank && s->f.blank(s->f.ctx, b) == 1)
				set_whole(s, b, true);
			else
				memset(sp->status + p, PAGE_USED, per);
		}
	}
}

static int space_init(struct appstore *s, struct space *sp, uint32_t reserve_from,
        uint32_t reserve_to) {
	sp->pages = 0;
	for (unsigned k = 0; k < s->f.nspans; k++)
		sp->pages += s->f.span[k].size / APPSTORE_PAGE;
	sp->status = malloc(sp->pages ? sp->pages : 1);
	sp->page_addr = malloc((sp->pages ? sp->pages : 1) * sizeof(uint32_t));
	if (!sp->status || !sp->page_addr) {
		free(sp->status);
		free(sp->page_addr);
		return fail(s, -ENOMEM, "out of memory");
	}
	unsigned p = 0;
	for (unsigned k = 0; k < s->f.nspans; k++)
		for (uint32_t a = s->f.span[k].start; a < s->f.span[k].start + s->f.span[k].size;
		        a += APPSTORE_PAGE, p++) {
			sp->page_addr[p] = a;
			sp->status[p] = page_erased(s, a) ? PAGE_FREE : PAGE_USED;
		}
	/* Pages that aren't erased must be before they are written; a live module's are never. */
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (!s->live[i] && !s->tomb[i])
			continue;
		for (uint32_t a = m->addr; a < m->addr + m->size; a += APPSTORE_PAGE) {
			unsigned q = page_index(sp, a);
			if (q < sp->pages && sp->page_addr[q] == a)
				sp->status[q] = PAGE_LIVE;
		}
	}
	doubt_blocks(s, sp);
	for (unsigned q = 0; q < sp->pages; q++)
		if ((sp->page_addr[q] >= reserve_from && sp->page_addr[q] < reserve_to) ||
		        (s->limit && sp->page_addr[q] >= s->limit) || readonly_at(s, sp->page_addr[q]))
			sp->status[q] = PAGE_RESERVED;
	return 0;
}

static void space_free(struct space *sp) {
	free(sp->status);
	free(sp->page_addr);
}

static unsigned page_index(const struct space *sp, uint32_t addr) {
	unsigned lo = 0, hi = sp->pages;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (sp->page_addr[mid] < addr)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

/* A block can be erased when no live module and no reserved page is in it. */
static bool block_erasable(const struct appstore *s, const struct space *sp, uint32_t block_addr,
        uint32_t block) {
	unsigned q = page_index(sp, block_addr);
	for (uint32_t a = 0; a < block && q < sp->pages; a += APPSTORE_PAGE, q++)
		if (sp->status[q] == PAGE_LIVE || sp->status[q] == PAGE_RESERVED)
			return false;
	(void)s;
	return true;
}

/* Where a record must end for its hot code, run at HOT_VA, and the rest of it to branch to each
 * other: BL reaches 32 MiB, and the hot window lies that far below the end of a 16 MiB apps area. A
 * record in memory runs its hot code where it is. */
static uint32_t reach_end(const struct appstore *s, uint32_t hot_va, uint32_t hot_size) {
	return hot_size && !in_memory(s) ? hot_va + 0x2000000u : NO_END;
}

static uint32_t record_end(const struct appstore *s, const struct appstore_module *m) {
	return reach_end(s, m->hot_va, m->hot_size);
}

/* Whether another used page of AT's block is in [from, to). */
static bool used_beside(const uint8_t *st, unsigned at, unsigned from, unsigned to, unsigned block) {
	unsigned first = at - at % block, last = first + block;
	for (unsigned i = from > first ? from : first; i < to && i < last; i++)
		if (i != at && st[i] == PAGE_USED)
			return true;
	return false;
}

/* The cheapest run of NEED bytes before TO (fewest blocks to erase): its address, or 0. One pass over
 * the pages, as a plan asks for every package on the UI thread. */
static uint32_t find_run(struct appstore *s, const struct space *sp, uint32_t need, uint32_t to,
        unsigned *erases) {
	uint32_t best = 0;
	unsigned best_cost = ~0u, n = need / APPSTORE_PAGE;
	for (unsigned k = 0; k < s->f.nspans && best_cost; k++) {
		const struct appstore_span *span = &s->f.span[k];
		uint32_t end = span->start + span->size < to ? span->start + span->size : to;
		if (span->readonly || end <= span->start)
			continue;
		const uint8_t *st = sp->status + page_index(sp, span->start);
		unsigned pages = (end - span->start) / APPSTORE_PAGE, block = span->block / APPSTORE_PAGE;
		unsigned a = 0, cost = 0; /* the window is [a, p) */
		bool erasable = false;
		for (unsigned p = 0; p < pages && best_cost; p++) {
			if (p % block == 0)
				erasable = block_erasable(s, sp, span->start + p * APPSTORE_PAGE, span->block);
			if (st[p] != PAGE_FREE && (st[p] != PAGE_USED || !erasable)) {
				a = p + 1;
				cost = 0;
				continue;
			}
			if (st[p] == PAGE_USED && !used_beside(st, p, a, p, block))
				cost++;
			if (p + 1 - a > n) {
				if (st[a] == PAGE_USED && !used_beside(st, a, a + 1, p + 1, block))
					cost--;
				a++;
			}
			if (p + 1 - a == n && cost < best_cost) {
				best = span->start + a * APPSTORE_PAGE;
				best_cost = cost;
			}
		}
	}
	if (erases)
		*erases = best_cost;
	return best_cost == ~0u ? 0 : best;
}

/* Erases the blocks under [addr, addr + need) that hold anything but free pages. */
static int prepare_run(struct appstore *s, struct space *sp, uint32_t addr, uint32_t need) {
	const struct appstore_span *span = &s->f.span[span_of(s, addr)];
	for (uint32_t p = addr; p < addr + need; p += APPSTORE_PAGE) {
		unsigned q = page_index(sp, p);
		if (sp->status[q] == PAGE_FREE)
			continue;
		uint32_t b = p - (p - span->start) % span->block;
		int ret = erase(s, b);
		if (ret)
			return fail(s, ret, "erase at %08lx failed", (unsigned long)b);
		for (uint32_t x = b; x < b + span->block; x += APPSTORE_PAGE)
			sp->status[page_index(sp, x)] = PAGE_FREE;
	}
	return 0;
}

void appstore_space(const struct appstore *s, uint32_t *free_bytes, uint32_t *total) {
	*total = 0;
	*free_bytes = 0;
	if (in_memory(s))
		return;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		*total += s->f.span[k].size;
		if (!s->f.span[k].readonly)
			*free_bytes += s->f.span[k].size;
	}
	for (unsigned i = 0; i < s->n; i++)
		if ((s->live[i] || s->tomb[i]) && !readonly_at(s, s->rec[i].addr))
			*free_bytes -= s->rec[i].size;
}

uint32_t appstore_room(const struct appstore *s, const char *bundle) {
	uint32_t room, total;
	appstore_space(s, &room, &total);
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (s->live[i] && !readonly_at(s, m->addr) &&
		        !strcmp(m->kind == APPSTORE_RESOURCES ? m->name : m->bundle, bundle))
			room += m->size;
	}
	return room;
}

/* --- Windows ---------------------------------------------------------------------------------- */

/* A free slot of SIZE bytes in a window, away from every live module's (EXCEPT keeps its own). */
static uint32_t window_slot(const struct appstore *s, bool hot, uint32_t size, int except) {
	uint32_t base = hot ? s->e.hot_window : s->e.data_window;
	uint32_t wsize = hot ? s->e.hot_window_size : s->e.data_window_size;
	if (!size)
		return base;
	for (uint32_t va = base; va + size <= base + wsize; va += APPSTORE_PAGE) {
		bool clash = false;
		for (unsigned i = 0; i < s->n && !clash; i++) {
			if (!s->live[i] || (int)i == except)
				continue;
			uint32_t o = hot ? s->rec[i].hot_va : s->rec[i].data_va;
			uint32_t on = up(hot ? s->rec[i].hot_size : s->rec[i].data_size, APPSTORE_PAGE);
			if (on && va < o + on && o < va + size) {
				clash = true;
				va = o + on - APPSTORE_PAGE;
			}
		}
		if (!clash)
			return va;
	}
	return 0;
}

/* --- Building a record ------------------------------------------------------------------------ */

struct build {
	struct appstore *s;
	struct hdr h;
	int kind;
	bool firmware; /* manifest "firmware": FW89's own, linked to the firmware-only names too */
	struct rsite *site; /* the relocations the record keeps (relocs.h) */
	uint32_t nsite, cap;
	bool collect;
	uint32_t start[ELFLOAD_REGIONS]; /* each region's first position */
	struct sprovider prov[PROVIDERS];
	unsigned nprov;
	bool waiting;
	char missing[NAME_FIELD];
	uint32_t data_reloc_end;
	int err;
};

static int add_provider(struct build *b, const char *name) {
	for (unsigned i = 0; i < b->nprov; i++)
		if (!strcmp(b->prov[i].name, name))
			return 0;
	struct appstore_module *p = provider_named(b->s, name, NULL);
	if (!p || b->nprov == PROVIDERS)
		return -ENOENT;
	memset(&b->prov[b->nprov], 0, sizeof(b->prov[0]));
	snprintf(b->prov[b->nprov].name, NAME_FIELD, "%s", name);
	b->prov[b->nprov++].seq = p->seq;
	return 0;
}

/* An import's address now: the core's, a library's export, or 0 for a missing one (the module
 * then waits). -ENOENT when its provider is there but doesn't export it. */
static int resolve(struct build *b, const char *name, const char *provider,
        struct elfload_symbol *out) {
	struct appstore *s = b->s;
	memset(out, 0, sizeof(*out));
	if (!strcmp(provider, "core")) {
		int ret = s->e.resolve_core(s->e.ctx, name, b->kind | (b->firmware ? APPSTORE_FIRMWARE : 0),
		        out);
		return ret;
	}
	struct appstore *in;
	struct appstore_module *p = provider_named(s, provider, &in);
	if (!p || (p->state != APPSTORE_READY && p->state != APPSTORE_STALE)) {
		if (!b->waiting)
			snprintf(b->missing, sizeof(b->missing), "%s", provider);
		b->waiting = true;
		return 0;
	}
	if (add_provider(b, provider))
		return -ENOENT;
	return appstore_export(in, p, name, &out->addr);
}

static int link_resolve(void *ctx, const char *name, const char *provider,
        struct elfload_symbol *out) {
	return resolve(ctx, name, provider, out);
}

/* A relocation as the record keeps it, or false when a move or a relink never changes its word
 * (relocs.h). */
static bool keep(struct rsite *out, unsigned region, unsigned r_arm, bool blx, int32_t import,
        unsigned target_region, const uint32_t start[ELFLOAD_REGIONS], uint32_t offset) {
	int t = rt_of_elf(r_arm);
	if (t < 0 || region >= ELFLOAD_REGIONS)
		return false;
	bool pcrel = rt_pcrel((unsigned)t);
	unsigned tgt = target_region < ELFLOAD_REGIONS ? target_region : RTGT_ABSOLUTE;
	if (import >= 0)
		out->key = RKEY_IMPORT(import);
	else if (pcrel ? tgt == region : tgt == RTGT_ABSOLUTE)
		return false;
	else
		out->key = RKEY_OWN(region, tgt, pcrel);
	out->pos = start[region] + offset;
	out->type = (uint8_t)t;
	out->blx = blx;
	return true;
}

static void link_reloc(void *ctx, const struct elfload_reloc *r) {
	struct build *b = ctx;
	if (b->err || !b->collect)
		return;
	if (r->region == ELFLOAD_DATA && r->offset + 4 > b->data_reloc_end)
		b->data_reloc_end = r->offset + 4;
	struct rsite site;
	if (!keep(&site, r->region, r->type, r->was_blx, r->import, r->target_region, b->start,
	            r->offset))
		return;
	if (b->nsite == b->cap) {
		uint32_t cap = b->cap ? b->cap * 2 : 64;
		struct rsite *n = realloc(b->site, cap * sizeof(*n));
		if (!n) {
			b->err = -ENOMEM;
			return;
		}
		b->site = n;
		b->cap = cap;
	}
	b->site[b->nsite++] = site;
}

/* The strings block: name, version, bundle. */
static uint32_t put(uint8_t *buf, uint32_t off, const void *p, uint32_t len) {
	if (buf)
		memcpy(buf + off, p, len);
	return off + len;
}

/* Sizes of a record for a module: metadata first, then code from the next page. */
struct layout {
	uint32_t strings, manifest, imports, exports, providers, relocs, res, code, hot, data, used,
	        size;
};

#define BIG_MODULE 0x10000u
#define META_SPARE                                                                 \
	1024u /* a big module's, so that its code stays where it is as the tables grow \
	       */

/* OLD_CODE: where the installed copy has its code, which is kept if the tables fit before it; or 0. */
static void plan(struct layout *l, uint32_t strings_len, uint32_t manifest_len,
        uint32_t imports_len, uint32_t nexports, uint32_t relocs_len, uint32_t res_dir,
        uint32_t code_size, uint32_t hot_size, uint32_t data_init, uint32_t res_bytes,
        uint32_t old_code) {
	uint32_t o = META_OFF;
	l->strings = o;
	o = up(o + strings_len, 4);
	l->manifest = o;
	o = up(o + manifest_len, 4);
	l->imports = o;
	o = up(o + imports_len, 4);
	l->exports = o;
	o += nexports * (uint32_t)sizeof(struct sexport);
	l->providers = o;
	o += PROVIDERS * (uint32_t)sizeof(struct sprovider);
	l->relocs = o;
	o = up(o + relocs_len, 4);
	l->res = o;
	o += res_dir;
	l->code = old_code >= o ? old_code
	                        : up(o + (code_size + res_bytes >= BIG_MODULE ? META_SPARE : 0), APPSTORE_PAGE);
	o = l->code + code_size;
	l->hot = up(o, APPSTORE_PAGE);
	o = l->hot + hot_size;
	l->data = up(o, 4);
	o = l->data + data_init;
	o = up(o, 4) + res_bytes;
	l->used = up(o, 4);
	l->size = up(l->used, APPSTORE_PAGE);
}

/* Keep indices stable during moves and relinks. Hidden read-only copies must
 * remain visible to readonly_copy() when their replacement is uninstalled. */
static unsigned record_slot(const struct appstore *s) {
	for (unsigned i = 0; i < s->n; i++)
		if (!s->live[i] && !s->tomb[i] && !readonly_at(s, s->rec[i].addr))
			return i;
	return s->n;
}

static void put_header(uint8_t *buf, struct hdr *h) {
	h->body_crc = appstore_crc32(0, buf + META_OFF, h->used - META_OFF);
	h->header_crc = appstore_crc32(0, h, offsetof(struct hdr, header_crc));
	memset(buf, 0xFF, META_OFF);
	memcpy(buf + HDR_OFF, h, sizeof(*h));
}

/* The bytes [FROM, TO) of the record in BUF, one call per page. */
static int program_pages(struct appstore *s, uint32_t addr, const uint8_t *buf, uint32_t from,
        uint32_t to) {
	int ret = 0;
	for (uint32_t o = from; !ret && o < to; o = (o / APPSTORE_PAGE + 1) * APPSTORE_PAGE) {
		uint32_t end = (o / APPSTORE_PAGE + 1) * APPSTORE_PAGE;
		ret = program(s, addr + o, buf + o, up((end < to ? end : to) - o, 4));
	}
	return ret;
}

/* The programmed record at ADDR read back, then its commit word. */
static int commit_record(struct appstore *s, uint32_t addr, const struct hdr *h) {
	static const uint32_t zero = 0;
	if (s->finish_step) {
		s->finish_step = false;
		step(s, APPSTORE_STEP_FINISH);
	}
	if (appstore_crc32(0, at(s, addr + META_OFF), h->used - META_OFF) != h->body_crc ||
	        memcmp(hdr_at(s, addr), h, sizeof(*h)) != 0)
		return fail(s, -EIO, "the record at %08lx reads back wrong", (unsigned long)addr);
	int ret = program(s, addr + COMMIT_OFF, &zero, 4);
	return ret ? fail(s, ret, "commit at %08lx failed", (unsigned long)addr) : 0;
}

/* Writes a built record at ADDR: header, body, check, commit. */
static int write_record(struct appstore *s, uint32_t addr, uint8_t *buf, struct hdr *h) {
	/* A commit must never publish a record that the table cannot track. */
	if (record_slot(s) == APPSTORE_MAX)
		return fail(s, -ENOSPC, "more than %d records", APPSTORE_MAX);
	h->stamp = s->stamp;
	put_header(buf, h);
	/* allocate() expected the whole record: what it programs is the used part and the commit. */
	uint32_t spared = h->size - (h->used - HDR_OFF + 4);
	s->work.bytes = s->work.bytes > spared ? s->work.bytes - spared : 0;
	if (in_memory(s)) { /* BUF is the record's own block */
		static const uint32_t zero = 0;
		worked(s, 0, h->used - HDR_OFF);
		if (s->finish_step) {
			s->finish_step = false;
			step(s, APPSTORE_STEP_FINISH);
		}
		memcpy(buf + COMMIT_OFF, &zero, 4);
		worked(s, 0, 4);
		s->e.seal(s->e.ctx, addr, h->size);
		return 0;
	}
	int ret = program_pages(s, addr, buf, HDR_OFF, h->used);
	if (ret)
		return fail(s, ret, "programming at %08lx failed", (unsigned long)addr);
	return commit_record(s, addr, h);
}

static int add_record(struct appstore *s, uint32_t addr) {
	unsigned i = record_slot(s);
	if (i == APPSTORE_MAX)
		return fail(s, -ENOSPC, "more than %d records", APPSTORE_MAX);
	fill(s, &s->rec[i], addr);
	s->live[i] = 1;
	s->kept[i] = 0;
	s->grabbed = 0;
	if (i == s->n)
		s->n++;
	return (int)i;
}

/* Finds room for SIZE bytes, compacting if need be (never moving what is in use or the record
 * EXCEPT). Returns the address or 0 (error[] says why). */
static int move_record(struct appstore *s, unsigned i, uint32_t avoid_from, uint32_t avoid_to);

/* Gives back the block of a record that was never finished. */
static void ungrab(struct appstore *s) {
	if (s->grabbed)
		s->e.drop(s->e.ctx, s->grabbed, s->grabbed_size);
	s->grabbed = 0;
}

/* Whether every record in [from, to) has a run of pages elsewhere. SP is the area now. */
static bool window_empties(const struct appstore *s, const struct space *sp, uint32_t from,
        uint32_t to) {
	bool *room = malloc((sp->pages ? sp->pages : 1) * sizeof(*room));
	if (!room)
		return false;
	unsigned p = 0;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		for (uint32_t b = span->start; b < span->start + span->size; b += span->block) {
			bool erasable = block_erasable(s, sp, b, span->block);
			for (uint32_t a = b; a < b + span->block && p < sp->pages; a += APPSTORE_PAGE, p++)
				room[p] = (a < from || a >= to) &&
				          (sp->status[p] == PAGE_FREE || (sp->status[p] == PAGE_USED && erasable));
		}
	}
	bool fits = true;
	for (unsigned i = 0; i < s->n && fits; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || m->addr >= to || m->addr + m->size <= from)
			continue;
		unsigned need = m->size / APPSTORE_PAGE, run = 0;
		fits = false;
		uint32_t last = record_end(s, m) - APPSTORE_PAGE;
		for (p = 0; p < sp->pages && !fits && sp->page_addr[p] <= last; p++) {
			if (run && sp->page_addr[p] != sp->page_addr[p - 1] + APPSTORE_PAGE)
				run = 0;
			run = room[p] ? run + 1 : 0;
			if (run == need) {
				memset(&room[p + 1 - need], 0, need * sizeof(*room));
				fits = true;
			}
		}
	}
	free(room);
	return fits;
}

/* The window of whole blocks before TO for SIZE bytes with the least live data, all of it records
 * smaller than SMALLER that can move away (none in use, nor EXCEPT): its address and *END, or 0. */
static uint32_t movable_window(struct appstore *s, const struct space *sp, uint32_t size, uint32_t to,
        int except, uint32_t smaller, uint32_t *end) {
	uint32_t best = 0, best_live = ~0u;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		uint32_t wsize = up(size, span->block);
		if (span->readonly)
			continue;
		uint32_t last = span->start + span->size < to ? span->start + span->size : to;
		for (uint32_t w = span->start; w + wsize <= last; w += span->block) {
			uint32_t live = 0;
			bool movable = !s->limit || w + wsize <= s->limit;
			for (unsigned i = 0; i < s->n && movable; i++) {
				const struct appstore_module *m = &s->rec[i];
				if ((!s->live[i] && !s->tomb[i]) || m->addr >= w + wsize || m->addr + m->size <= w)
					continue;
				/* Moving relinks imports, so a missing one pins the record. */
				if (s->tomb[i] || (int)i == except || (s->e.in_use && s->e.in_use(s->e.ctx, m)) ||
				        m->state == APPSTORE_REBUILD || m->size >= smaller)
					movable = false;
				live += m->size;
			}
			if (movable && live < best_live && window_empties(s, sp, w, w + wsize)) {
				best = w;
				best_live = live;
				*end = w + wsize;
			}
		}
	}
	return best;
}

static uint32_t allocate(struct appstore *s, uint32_t size, uint32_t to, int except) {
	struct space sp;
	if (in_memory(s)) {
		ungrab(s);
		s->grabbed = s->e.grab(s->e.ctx, size);
		s->grabbed_size = size;
		if (s->grabbed)
			expect(s, 0, size);
		else
			fail(s, -ENOMEM, "needs %lu KiB of memory", (unsigned long)(size / 1024));
		return s->grabbed;
	}
	if (space_init(s, &sp, 0, 0))
		return 0;
	unsigned erases;
	uint32_t a = find_run(s, &sp, size, to, &erases);
	if (a)
		expect(s, erases, size);
	if (a && prepare_run(s, &sp, a, size))
		a = 0;
	space_free(&sp);
	if (a)
		return a;
	/* Compaction: the window of whole blocks with the least live data that can move away. */
	for (int attempt = 0; attempt < 4; attempt++) {
		if (space_init(s, &sp, 0, 0))
			return 0;
		uint32_t best_end = 0, best = movable_window(s, &sp, size, to, except, ~0u, &best_end);
		space_free(&sp);
		if (!best)
			break;
		bool moved = true;
		for (unsigned i = 0; i < s->n && moved; i++) {
			const struct appstore_module *m = &s->rec[i];
			if (s->live[i] && m->addr < best_end && m->addr + m->size > best)
				moved = move_record(s, i, best, best_end) == 0;
		}
		if (!moved)
			break;
		if (space_init(s, &sp, 0, 0))
			return 0;
		a = find_run(s, &sp, size, to, &erases);
		if (a)
			expect(s, erases, size);
		if (a && prepare_run(s, &sp, a, size))
			a = 0;
		space_free(&sp);
		if (a)
			return a;
	}
	uint32_t free_bytes, total;
	appstore_space(s, &free_bytes, &total);
	fail(s, -ENOSPC, "needs %lu KiB%s, %lu KiB free", (unsigned long)(size / 1024),
	        to == NO_END ? "" : " in the first part of the area", (unsigned long)(free_bytes / 1024));
	return 0;
}

/* --- Updating a record where it is
 * ----------------------------------------------------------------
 *
 * A new version of a big module that differs from the installed one in a few erase blocks is
 * written over it, only those blocks. The old copy is retired before the first erase and the new
 * one committed after the last write, so a power cut in between leaves the module uninstalled, to
 * install again; every other module stays, since no block with another live record is erased. */

/* What a new version has at OFF of its record; without BYTES it counts as changed. */
struct part {
	uint32_t off, len;
	const void *bytes;
};

static bool block_changes(const struct appstore *s, const struct appstore_module *old, uint32_t from,
        uint32_t to, const struct part *part, unsigned nparts) {
	for (unsigned i = 0; i < nparts; i++) {
		uint32_t a = old->addr + part[i].off, b = a + part[i].len;
		a = a > from ? a : from;
		b = b < to ? b : to;
		if (a < b && (!part[i].bytes ||
		                     memcmp((const uint8_t *)part[i].bytes + (a - old->addr - part[i].off),
		                             at(s, a), b - a) != 0))
			return true;
	}
	return false;
}

static bool provides(const struct appstore *s, const struct appstore_module *lib) {
	for (unsigned i = 0; i < s->n; i++) {
		const struct sprovider *pv;
		if (!s->live[i] || is_resources(&s->rec[i]))
			continue;
		unsigned np = providers_of(s, &s->rec[i], &pv);
		for (unsigned k = 0; k < np; k++)
			if (!strncmp(pv[k].name, lib->name, NAME_FIELD))
				return true;
	}
	return false;
}

/* Whether another record that must stay is in [FROM, TO): the first one's index in *I from there
 * on. */
static bool neighbour(
        const struct appstore *s, unsigned old, uint32_t from, uint32_t to, unsigned *i) {
	for (; *i < s->n; ++*i)
		if (*i != old && (s->live[*i] || s->tomb[*i]) && s->rec[*i].addr < to &&
		        s->rec[*i].addr + s->rec[*i].size > from)
			return true;
	return false;
}

/* Whether the new version of record OLD, SIZE bytes in the parts PART, is better written over it
 * than at a new place, for which the store would write SIZE bytes and, for a library, its users.
 * Small neighbours leave the blocks to erase for it first. */
static bool update_in_place(
        struct appstore *s, unsigned old, uint32_t size, const struct part *part, unsigned nparts) {
	const struct appstore_module m = s->rec[old];
	if (in_memory(s) || readonly_at(s, m.addr) || size > m.size ||
	        (s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[old])))
		return false;
	const struct appstore_span *span = &s->f.span[span_of(s, m.addr)];
	uint32_t block = span->block, first = m.addr - (m.addr - span->start) % block;
	uint32_t end = first + up(m.addr + m.size - first, block);
	uint32_t apart = size, here = 0, blocks = 0;
	for (unsigned i = 0; i < s->n && m.kind == APPSTORE_LIBRARY; i++) {
		const struct sprovider *pv;
		unsigned np = s->live[i] && !is_resources(&s->rec[i]) ? providers_of(s, &s->rec[i], &pv) : 0;
		for (unsigned k = 0; k < np; k++)
			if (!strncmp(pv[k].name, m.name, NAME_FIELD))
				apart += s->rec[i].size;
	}
	for (uint32_t b = first; b < end; b += block) {
		if (!block_changes(s, &m, b, b + block, part, nparts))
			continue;
		here += block;
		blocks++;
		for (unsigned i = 0; neighbour(s, old, b, b + block, &i); i++) {
			const struct appstore_module *n = &s->rec[i];
			if (s->tomb[i] || (!is_resources(n) && n->state != APPSTORE_READY && n->state != APPSTORE_WAITING) ||
			        (s->e.in_use && s->e.in_use(s->e.ctx, n)) || provides(s, n))
				return false;
			here += n->size;
		}
	}
	if (here >= apart)
		return false;
	for (uint32_t b = first; b < end; b += block)
		if (block_changes(s, &m, b, b + block, part, nparts))
			for (unsigned i = 0; neighbour(s, old, b, b + block, &i); i++)
				if (move_record(s, i, first, end))
					return false;
	/* Making room for them may have moved anything, OLD too. */
	if (!s->live[old] || s->rec[old].addr != m.addr || s->rec[old].seq != m.seq)
		return false;
	for (uint32_t b = first; b < end; b += block) {
		unsigned i = 0;
		if (block_changes(s, &m, b, b + block, part, nparts) && neighbour(s, old, b, b + block, &i))
			return false;
	}
	expect(s, blocks, blocks * block);
	return true;
}

/* Writes the record built in BUF over record OLD, which update_in_place() took. */
static int write_over(struct appstore *s, unsigned old, uint8_t *buf, struct hdr *h) {
	uint32_t addr = s->rec[old].addr;
	const struct appstore_span *span = &s->f.span[span_of(s, addr)];
	uint32_t first = addr - (addr - span->start) % span->block, end = addr + h->used;
	h->size = s->rec[old].size;
	h->stamp = s->stamp;
	put_header(buf, h);
	int ret = mark_dead(s, &s->rec[old]);
	if (ret)
		return fail(s, ret, "can't retire %s", s->rec[old].name);
	s->live[old] = 0;
	uint32_t spared = 0;
	/* The header's block last. */
	for (uint32_t b = end - 1 - (end - 1 - first) % span->block; !ret && b >= first; b -= span->block) {
		uint32_t from = b > addr ? b - addr : 0;
		uint32_t to = b + span->block < end ? b + span->block - addr : h->used;
		if (b != first && !memcmp(buf + from, at(s, addr + from), to - from))
			continue;
		spared += span->block - (to - from);
		ret = erase(s, b);
		if (!ret)
			ret = program_pages(s, addr, buf, b == first ? HDR_OFF : from, to);
		if (b < span->block)
			break;
	}
	s->work.bytes = s->work.bytes > spared ? s->work.bytes - spared : 0;
	if (ret)
		return fail(s, ret, "writing at %08lx failed", (unsigned long)addr);
	return commit_record(s, addr, h);
}

/* Where a record of SIZE bytes for ADDR is built: its own block in memory, else a buffer. */
static uint8_t *build_buffer(struct appstore *s, uint32_t addr, uint32_t size) {
	return in_memory(s) ? (uint8_t *)(uintptr_t)at(s, addr) : malloc(size);
}

static void build_buffer_free(struct appstore *s, uint8_t *buf) {
	if (!in_memory(s))
		free(buf);
}

/* Room before END and outside [from, to) without compaction: for moving a record out of the way. */
static uint32_t allocate_outside(struct appstore *s, uint32_t size, uint32_t end, uint32_t from,
        uint32_t to) {
	struct space sp;
	if (space_init(s, &sp, from, to))
		return 0;
	unsigned erases = 0;
	uint32_t a = find_run(s, &sp, size, end, &erases);
	if (a)
		expect(s, erases, size);
	if (a && prepare_run(s, &sp, a, size))
		a = 0;
	space_free(&sp);
	if (!a)
		fail(s, -ENOSPC, "no room to move a module");
	return a;
}

/* --- Linking a stored record again -------------------------------------------------------------- */

static int retire(struct appstore *s, unsigned old) {
	if (in_memory(s)) {
		uint32_t addr = s->rec[old].addr, size = s->rec[old].size;
		s->live[old] = 0;
		memset(&s->rec[old], 0, sizeof(s->rec[old]));
		s->e.drop(s->e.ctx, addr, size);
		return 0;
	}
	int ret = mark_dead(s, &s->rec[old]);
	if (ret)
		return fail(s, ret, "can't retire %s", s->rec[old].name);
	s->live[old] = 0;
	return 0;
}

/* M's imports resolved now, into ADDR_OF (NULL: only whether they can be): 0 (also while a provider
 * is missing: b->waiting), or an error with M's missing import: -ENOENT when a provider no longer
 * has it, -EPROTO when it takes a newer structure than M was built with. */
static int imports(struct appstore *s, struct appstore_module *m, struct build *b,
        uint32_t *addr_of, const struct hdr *h, const char *imp) {
	const char *abi = appstore_manifest(m, "abi", 0);
	for (uint32_t k = 0; k < h->nimports; k++) {
		const char *name = imp, *provider = imp + strlen(imp) + 1;
		imp = provider + strlen(provider) + 1;
		struct elfload_symbol sym;
		int r = resolve(b, name, provider, &sym);
		if (r == -ENOENT) {
			snprintf(m->missing, sizeof(m->missing), "%s", name);
			return fail(s, -ENOENT, "made for another version of %s, which has no %s", provider,
			        name);
		}
		if (r)
			return fail(s, r, "%s: can't resolve %s", m->name, name);
		const char *refused = struct_refused(s, abi, sym.structs);
		if (refused) {
			snprintf(m->missing, sizeof(m->missing), "%s", name);
			return fail(s, -EPROTO, "%s: %s takes a newer struct %s", m->name, name,
			        refused);
		}
		if (addr_of)
			addr_of[k] = sym.addr;
	}
	return 0;
}

static int import_addresses(
        struct appstore *s, struct appstore_module *m, struct build *b, uint32_t *addr_of) {
	const struct hdr *h = hdr_of(s, m);
	return imports(s, m, b, addr_of, h, (const char *)at(s, m->addr + h->imports_off));
}

static struct build relink_build(struct appstore *s, const struct appstore_module *m) {
	return (struct build){.s = s, .kind = (int)hdr_of(s, m)->kind,
	        .firmware = appstore_manifest(m, "firmware", 0) != NULL};
}

/* The word starting in [from,to) belongs to this chunk. The caller carries four
 * extra bytes into the next chunk for sites straddling a program boundary. */
static int relocate(struct appstore *s, const char *name, const struct hdr *header,
        const uint8_t *block, const uint32_t *old_base, const uint8_t *ven, uint32_t addr,
        const uint32_t *addr_of, uint8_t *buf, uint32_t from, uint32_t to) {
	struct hdr h = *header;
	uint32_t start[ELFLOAD_REGIONS], end[ELFLOAD_REGIONS], blen = h.relocs_len;
	relocs_layout(h.code_size, h.hot_size, h.data_init, start, end);
	int ret = 0;
	uint32_t new_base[ELFLOAD_REGIONS] = {addr + h.code_off, h.hot_va, h.data_va};
	uint32_t region_off[ELFLOAD_REGIONS] = {h.code_off, h.hot_off, h.data_off};
	const uint8_t *p = block, *stop = block + blen;
	struct rstream st;
	while (!ret && relocs_stream(&p, stop, &st) > 0) {
		struct rcursor c;
		rcursor_init(&c, &st);
		while (!ret && rcursor_next(&c) > 0) {
			int r = relocs_region(start, end, c.pos);
			uint32_t off = c.pos - start[r];
			uint32_t pos = region_off[r] + off;
			if (pos < from || pos >= to)
				continue;
			uint8_t *w = buf + (pos - from);
			if (RKEY_IS_IMPORT(st.key)) {
				uint32_t k = RKEY_K(st.key), veneer = 8 * k + h.veneers;
				uint32_t S_old = rd32(ven + 8 * k + 4);
				int32_t A;
				const uint8_t *was = w;
				if (rword_addend(c.type, was, old_base[r] + off, S_old,
				            old_base[ELFLOAD_CODE] + veneer, &A)) {
					ret = fail(s, -EIO, "%s: a relocated word at %lx doesn't read back", name,
					        (unsigned long)c.pos);
					break;
				}
				struct elfload_reloc er = {.region = (uint8_t)r,
				        .type = (uint8_t)rt_elf(c.type),
				        .thumb = addr_of[k] & 1,
				        .import = (int32_t)k,
				        .offset = off,
				        .addend = A};
				if (elfload_apply(
				            &er, w, new_base[r] + off, addr_of[k], new_base[ELFLOAD_CODE] + veneer))
					ret = fail(s, -ERANGE, "%s: a branch out of reach after the relink", name);
			} else {
				unsigned src = RKEY_SRC(st.key), tgt = RKEY_TGT(st.key);
				uint32_t d = (tgt < ELFLOAD_REGIONS ? new_base[tgt] - old_base[tgt] : 0) -
				             (RKEY_PCREL(st.key) ? new_base[src] - old_base[src] : 0);
				if (d && rword_shift(c.type, w, (int32_t)d))
					ret = fail(s, -ERANGE, "%s: a branch out of reach after the move", name);
			}
		}
	}

	return ret;
}

/* --- Linking a record again where it lies -------------------------------------------------------
 *
 * For a stale module with no room for a second copy. Its regions keep their addresses, so only what
 * depends on its imports changes, often a few words. Those are worked out first and kept in a file,
 * as they will be: writing one twice does no harm. Each erase block with some of them, whatever
 * else is in it, is kept in another file while it is erased and programmed. After a power cut the
 * mount writes that block again, and the next relink the blocks that are left. */

#define WORDS_MAGIC 0x31575246u /* "FRW1" */
#define BLOCK_MAGIC 0x31425246u /* "FRB1" */

struct kept { /* both files start with it */
	uint32_t magic, crc; /* over all that follows */
	uint32_t addr, n;    /* the record and its changes; the block and its bytes */
};

struct changes {
	struct kept k;
	struct change {
		uint32_t off, word; /* in the record */
	} at[];
};

struct kept_block {
	struct kept k;
	uint32_t others; /* other_records() */
	uint8_t bytes[];
};

static uint32_t kept_crc(const void *file, size_t len) {
	return appstore_crc32(0, (const uint8_t *)file + offsetof(struct kept, addr),
	        len - offsetof(struct kept, addr));
}

/* File FILE in *OUT, NULL for none or one that isn't whole: 0 or -ENOMEM. */
static int kept_load(const struct appstore *s, int file, uint32_t magic, size_t head, size_t each,
        void *out) {
	size_t len = 0;
	void *data = NULL;
	int ret = s->e.kept(s->e.ctx, file, &data, &len);
	struct kept *k = data;
	if (k && (len < head || k->magic != magic || k->n != (len - head) / each ||
	                 (len - head) % each || k->crc != kept_crc(k, len))) {
		free(k);
		k = NULL;
	}
	memcpy(out, &k, sizeof(k));
	return ret == -ENOMEM ? ret : 0;
}

static int load_changes(const struct appstore *s, struct changes **c) {
	return kept_load(s, APPSTORE_FILE_WORDS, WORDS_MAGIC, sizeof(struct changes),
	        sizeof(struct change), c);
}

static int keep_file(struct appstore *s, int file, uint32_t magic, struct kept *k, size_t len) {
	k->magic = magic;
	k->crc = kept_crc(k, len);
	return s->e.keep(s->e.ctx, file, k, len);
}

static int forget(struct appstore *s, int file) {
	return s->e.keep(s->e.ctx, file, NULL, 0);
}

static int add_changes(const struct appstore *s, struct changes **list, uint32_t off,
        const uint8_t *buf, uint32_t len) {
	struct changes *c = *list;
	for (uint32_t i = 0; i < len; i += 4) {
		uint32_t word = ERASED;
		memcpy(&word, buf + i, len - i < 4 ? len - i : 4);
		if (word == rd32(at(s, c->k.addr + off + i)))
			continue;
		if (c->k.n % 256 == 0) {
			c = realloc(c, sizeof(*c) + (c->k.n + 256) * sizeof(c->at[0]));
			if (!c)
				return -ENOMEM;
			*list = c;
		}
		c->at[c->k.n++] = (struct change){off + i, word};
	}
	return 0;
}

/* The control words and headers of all records that don't start in [FROM, TO): as long as that
 * block is the only one written they stay, unless a PC writes the area. */
static uint32_t other_records(const struct appstore *s, uint32_t from, uint32_t to) {
	uint32_t crc = 0;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		uint32_t end = s->f.span[k].start + s->f.span[k].size;
		for (uint32_t a = s->f.span[k].start; a < end; a += APPSTORE_PAGE)
			if ((a < from || a >= to) && !memcmp(hdr_at(s, a)->magic, MAGIC, 8)) {
				crc = appstore_crc32(crc, &a, 4);
				crc = appstore_crc32(crc, at(s, a), META_OFF);
			}
	}
	return crc;
}

/* LEN bytes at A with B's in place of the flash's and C's changes made. */
static void changed(const struct appstore *s, const struct changes *c, const struct kept_block *b,
        uint32_t a, uint32_t len, uint8_t *out) {
	memcpy(out, at(s, a), len);
	for (uint32_t i = 0; b && i < len; i += APPSTORE_PAGE)
		if (a + i >= b->k.addr && a + i < b->k.addr + b->k.n)
			memcpy(out + i, b->bytes + (a + i - b->k.addr), APPSTORE_PAGE);
	for (uint32_t i = 0; i < c->k.n; i++) {
		uint32_t to = c->k.addr + c->at[i].off;
		if (to >= a && to - a < len)
			memcpy(out + (to - a), &c->at[i].word, 4);
	}
}

/* Whether C (and B) still belong to what is in flash, which makes the record a whole one: 1, 0 or
 * -ENOMEM. */
static int changes_fit(const struct appstore *s, const struct changes *c, const struct kept_block *b) {
	int span = span_of(s, c->k.addr);
	if (span < 0 || readonly_at(s, c->k.addr) || c->k.addr % APPSTORE_PAGE)
		return 0;
	uint32_t room = s->f.span[span].start + s->f.span[span].size - c->k.addr;
	if (b && (span_of(s, b->k.addr) != span || b->k.n != s->f.span[span].block ||
	                 (b->k.addr - s->f.span[span].start) % b->k.n ||
	                 b->others != other_records(s, b->k.addr, b->k.addr + b->k.n)))
		return 0;
	uint8_t *page = malloc(APPSTORE_PAGE);
	struct hdr h;
	if (!page)
		return -ENOMEM;
	changed(s, c, b, c->k.addr, APPSTORE_PAGE, page);
	memcpy(&h, page + HDR_OFF, sizeof(h));
	bool ok = rd32(page + COMMIT_OFF) == 0 && rd32(page + DEAD_OFF) == ERASED &&
	          !memcmp(h.magic, MAGIC, 8) &&
	          appstore_crc32(0, &h, offsetof(struct hdr, header_crc)) == h.header_crc &&
	          h.size <= room && h.used <= h.size && h.used >= META_OFF;
	uint32_t crc = 0;
	for (uint32_t o = 0; ok && o < h.used; o += APPSTORE_PAGE) {
		uint32_t from = o ? 0 : META_OFF, to = h.used - o < APPSTORE_PAGE ? h.used - o : APPSTORE_PAGE;
		if (o)
			changed(s, c, b, c->k.addr + o, APPSTORE_PAGE, page);
		crc = appstore_crc32(crc, page + from, to - from);
	}
	free(page);
	return ok && crc == h.body_crc;
}

static int write_block(struct appstore *s, const struct kept_block *b) {
	int ret = erase(s, b->k.addr);
	for (uint32_t o = 0; !ret && o < b->k.n; o += APPSTORE_PAGE) {
		uint32_t i = 0;
		while (i < APPSTORE_PAGE && b->bytes[o + i] == 0xFF)
			i++;
		if (i < APPSTORE_PAGE)
			ret = program(s, b->k.addr + o, b->bytes + o, APPSTORE_PAGE);
	}
	if (!ret && memcmp(at(s, b->k.addr), b->bytes, b->k.n))
		ret = -EIO;
	/* What is in the block comes back with the next mount. */
	for (unsigned i = 0; ret && i < s->n; i++)
		if (s->rec[i].addr < b->k.addr + b->k.n && s->rec[i].addr + s->rec[i].size > b->k.addr)
			s->live[i] = s->tomb[i] = 0;
	if (!ret)
		ret = forget(s, APPSTORE_FILE_BLOCK);
	s->torn = ret != 0;
	return ret ? fail(s, ret, "writing at %08lx failed", (unsigned long)b->k.addr) : 0;
}

/* Whether flash still lacks one of C's changes in [FROM, TO). */
static bool differs(const struct appstore *s, const struct changes *c, uint32_t from, uint32_t to) {
	for (uint32_t i = 0; i < c->k.n; i++) {
		uint32_t a = c->k.addr + c->at[i].off;
		if (a >= from && a < to && rd32(at(s, a)) != c->at[i].word)
			return true;
	}
	return false;
}

/* Makes the changes that flash still lacks in record I, then forgets them. */
static int make_changes(struct appstore *s, unsigned i, const struct changes *c) {
	struct appstore_module *m = &s->rec[i];
	const struct appstore_span *span = &s->f.span[span_of(s, m->addr)];
	uint32_t block = span->block, first = m->addr - (m->addr - span->start) % block;
	uint32_t end = m->addr + m->size;
	struct kept_block *b = malloc(sizeof(*b) + block);
	unsigned blocks = 0;
	int ret = b ? 0 : fail(s, -ENOMEM, "out of memory");
	for (uint32_t a = first; !ret && a < end; a += block) {
		if (!differs(s, c, a, a + block))
			continue;
		blocks++;
		for (unsigned k = 0; !ret && neighbour(s, i, a, a + block, &k); k++)
			if (s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[k]))
				ret = fail(s, -EBUSY, "%s is in use", s->rec[k].name);
	}
	if (!ret)
		expect(s, blocks, blocks * block);
	for (uint32_t a = first; !ret && a < end; a += block) {
		if (!differs(s, c, a, a + block))
			continue;
		b->k.addr = a;
		b->k.n = block;
		b->others = other_records(s, a, a + block);
		changed(s, c, NULL, a, block, b->bytes);
		ret = keep_file(s, APPSTORE_FILE_BLOCK, BLOCK_MAGIC, &b->k, sizeof(*b) + block);
		if (ret)
			fail(s, ret, "no room for the files of a relink");
		else
			ret = write_block(s, b);
	}
	free(b);
	if (s->torn)
		return ret;
	const struct hdr *h = hdr_of(s, m);
	if (!ret && appstore_crc32(0, at(s, m->addr + META_OFF), h->used - META_OFF) != h->body_crc)
		ret = fail(s, -EIO, "the record at %08lx reads back wrong", (unsigned long)m->addr);
	if (!ret)
		ret = forget(s, APPSTORE_FILE_WORDS);
	if (!ret)
		s->unfinished = 0;
	if (h->seq >= s->next_seq)
		s->next_seq = h->seq + 1;
	fill(s, m, m->addr);
	m->unfinished = s->unfinished != 0;
	return ret;
}

/* Starts on the changes C of record I. An error before the first write leaves it as it was. */
static int change_record(struct appstore *s, unsigned i, struct changes *c) {
	uint32_t writes = s->writes;
	int ret = keep_file(s, APPSTORE_FILE_WORDS, WORDS_MAGIC, &c->k,
	        sizeof(*c) + c->k.n * sizeof(c->at[0]));
	if (ret)
		return fail(s, ret, "no room for the files of a relink");
	s->unfinished = c->k.addr;
	s->rec[i].unfinished = true;
	ret = make_changes(s, i, c);
	if (ret && s->writes == writes) {
		forget(s, APPSTORE_FILE_WORDS);
		s->unfinished = 0;
		s->rec[i].unfinished = false;
	}
	return ret;
}

/* Ends the relink that a power cut or a full disk stopped. */
static int finish_changes(struct appstore *s) {
	if (s->torn)
		return fail(s, -EIO, "the flash or the disk refused a write");
	for (unsigned i = 0; i < s->n; i++) {
		if (!s->live[i] || !s->rec[i].unfinished)
			continue;
		struct changes *c;
		int ret = load_changes(s, &c);
		if (!ret && (!c || c->k.addr != s->unfinished))
			ret = -EIO;
		ret = ret ? fail(s, ret, "%s: can't read the files of its relink", s->rec[i].name)
		          : make_changes(s, i, c);
		free(c);
		compute_states(s);
		return ret;
	}
	/* It was uninstalled or replaced meanwhile. */
	s->unfinished = 0;
	return forget(s, APPSTORE_FILE_WORDS);
}

static int resume(struct appstore *s) {
	struct changes *c = NULL;
	struct kept_block *b = NULL;
	if (!s->e.kept || in_memory(s))
		return 0;
	int ret = load_changes(s, &c);
	if (!ret)
		ret = kept_load(s, APPSTORE_FILE_BLOCK, BLOCK_MAGIC, sizeof(*b), 1, &b);
	int fit = !ret && c ? changes_fit(s, c, b) : 0;
	if (fit < 0)
		ret = fit;
	/* The block also when it reads right: a cut program or erase may have left weak cells. If that
	 * fails, the other records are still listed (appstore.torn). */
	if (!ret && b && fit)
		write_block(s, b);
	else if (!ret && b)
		forget(s, APPSTORE_FILE_BLOCK);
	if (!ret && fit && (s->torn || differs(s, c, 0, NO_END)))
		s->unfinished = c->k.addr;
	else if (!ret && c)
		forget(s, APPSTORE_FILE_WORDS);
	free(b);
	free(c);
	return ret ? fail(s, ret, "no memory for the files of a relink") : 0;
}

uint32_t appstore_relink_needs(const struct appstore *s, const struct appstore_module *m) {
	if (!s->e.keep || in_memory(s) || readonly_at(s, m->addr))
		return m->size;
	const struct hdr *h = hdr_of(s, m);
	uint32_t words = h->nimports + (META_OFF - HDR_OFF + PROVIDERS * (uint32_t)sizeof(struct sprovider)) / 4;
	const uint8_t *p = at(s, m->addr + h->relocs_off), *end = p + h->relocs_len;
	struct rstream st;
	while (relocs_stream(&p, end, &st) > 0)
		if (RKEY_IS_IMPORT(st.key))
			words += st.count;
	return s->f.span[span_of(s, m->addr)].block + words * (uint32_t)sizeof(struct change);
}

#define WINDOW (32u * 1024u)

/* A replacement owns every erase block it will touch. The old record is
 * retired only on the first actual change, after checking the incoming bytes. */
static int replace_block(struct appstore *s, unsigned old, uint32_t base) {
	if (s->live[old]) {
		int ret = retire(s, old);
		if (ret)
			return ret;
	}
	return erase(s, base);
}

/* The metadata is ready only after the final read. A block straddling
 * metadata and code may already have had its new code programmed. Otherwise
 * preserve its identical code tail across the header erase. */
static int replace_meta(struct appstore *s, unsigned old, const struct hdr *h, uint8_t *meta,
        uint8_t *buf, uint32_t block, bool split_erased) {
	uint32_t addr = s->rec[old].addr;
	for (uint32_t to = h->code_off; to > HDR_OFF;) {
		uint32_t base = (addr + to - 1) / block * block;
		uint32_t from = base > addr ? base - addr : HDR_OFF;
		int ret = 0;
		if (to != h->code_off || !split_erased) {
			if (from != HDR_OFF && !memcmp(at(s, addr + from), meta + from, to - from)) {
				to = from;
				continue;
			}
			uint32_t end = base + block - addr;
			if (end > h->used)
				end = h->used;
			if (end > to)
				memcpy(buf, at(s, addr + to), end - to);
			ret = replace_block(s, old, base);
			if (!ret && end > to)
				ret = program_pages(s, addr + to, buf, 0, end - to);
		}
		if (!ret)
			ret = program_pages(s, addr, meta, from, to);
		if (ret)
			return ret;
		to = from;
	}
	return 0;
}

/* Stream the code first. Compare final relocated bytes, since the package
 * digests describe the prelinked input. OLD is -1 for a fresh allocation. With CHANGES nothing is
 * written: it gets the words that differ from the record at ADDR. */
static int stream_body(struct appstore *s, const char *name, struct hdr *h, uint8_t *meta,
        uint32_t addr, const uint32_t *old_base, const uint8_t *ven, const uint32_t *symbols,
        appstore_read *read, void *ctx, int old, struct changes **changes) {
	uint32_t block = old < 0 ? WINDOW : s->f.span[span_of(s, addr)].block;
	uint8_t *buf = malloc(block + 4);
	if (!buf)
		return -ENOMEM;
	int ret = 0;
	bool split_erased = false;
	uint32_t carry = 0;
	h->body_crc = appstore_crc32(0, meta + META_OFF, h->code_off - META_OFF);
	for (uint32_t off = h->code_off; !ret && off < h->used;) {
		uint32_t left = h->used - off, n = block;
		if (old >= 0)
			n -= (addr + off) % block;
		if (n > left)
			n = left;
		uint32_t extra = left > n ? 4 : 0;
		if (n + extra > carry)
			ret = read(ctx, buf + carry, n + extra - carry);
		if (ret)
			break;
		if (h->relocs_len)
			ret = relocate(s, name, h, meta + h->relocs_off, old_base, ven, addr, symbols, buf, off,
			        off + n);
		if (ret)
			break;
		for (uint32_t k = 0; k < h->nimports; k++) {
			uint32_t o = h->code_off + h->veneers + 8 * k + 4;
			if (o >= off && o < off + n)
				memcpy(buf + (o - off), symbols + k, 4);
		}
		h->body_crc = appstore_crc32(h->body_crc, buf, n);
		if (n == left)
			ret = read(ctx, NULL, 0);
		if (!ret && changes) {
			ret = add_changes(s, changes, off, buf, n);
		} else if (!ret && (old < 0 || memcmp(at(s, addr + off), buf, n))) {
			if (old >= 0) {
				uint32_t base = (addr + off) / block * block;
				ret = replace_block(s, (unsigned)old, base);
				if (base < addr + h->code_off)
					split_erased = true;
			}
			if (!ret)
				ret = program_pages(s, addr + off, buf, 0, n);
		}
		carry = extra;
		memcpy(buf, buf + n, extra);
		off += n;
	}
	if (!ret && h->used == h->code_off)
		ret = read(ctx, NULL, 0);
	if (!ret) {
		h->seq = s->next_seq++;
		h->stamp = s->stamp;
		h->header_crc = appstore_crc32(0, h, offsetof(struct hdr, header_crc));
		memcpy(meta + HDR_OFF, h, sizeof(*h));
		ret = changes   ? add_changes(s, changes, HDR_OFF, meta + HDR_OFF, h->code_off - HDR_OFF)
		      : old < 0 ? program_pages(s, addr, meta, HDR_OFF, h->code_off)
		                : replace_meta(s, (unsigned)old, h, meta, buf, block, split_erased);
	}
	free(buf);
	if (!ret && !changes)
		ret = commit_record(s, addr, h);
	if (ret && old >= 0 && !s->live[old])
		compute_states(s);
	return ret;
}

static int flash_read(void *ctx, void *dst, uint32_t len) {
	const uint8_t **p = ctx;
	if (len)
		memcpy(dst, *p, len);
	*p += len;
	return 0;
}

/* Writes record I again at a new place with its imports resolved now: a move (AVOID: the window
 * it leaves) or a relink, which changes it where it lies if there is no room. Each kept word is
 * rebased by its regions' moves, an import's from the addend it reads back with (relocs.h). */
static int rewrite(struct appstore *s, unsigned i, uint32_t avoid_from, uint32_t avoid_to) {
	struct appstore_module *m = &s->rec[i];
	if (s->torn)
		return fail(s, -EIO, "the flash or the disk refused a write");
	if (m->unfinished) {
		int ret = finish_changes(s);
		if (ret)
			return ret;
	}
	const struct hdr *oh = hdr_of(s, m);
	uint32_t start[ELFLOAD_REGIONS], end[ELFLOAD_REGIONS];
	relocs_layout(oh->code_size, oh->hot_size, oh->data_init, start, end);
	uint32_t blen = oh->relocs_len;
	const uint8_t *block = at(s, m->addr + oh->relocs_off);
	struct hdr h = *oh;
	if (relocs_check(block, blen, start, end, h.nimports, h.nrel, &h.ncross))
		return fail(s, -EIO, "%s: damaged relocations", m->name);
	uint32_t addr = avoid_to ? allocate_outside(s, h.size, record_end(s, m), avoid_from, avoid_to)
	                         : allocate(s, h.size, record_end(s, m), (int)i);
	struct changes *changes = NULL;
	if (!addr && !avoid_to && s->e.keep && !in_memory(s) && !s->unfinished &&
	        !readonly_at(s, m->addr)) {
		changes = calloc(1, sizeof(*changes));
		if (!changes)
			return fail(s, -ENOMEM, "out of memory");
		changes->k.addr = addr = m->addr;
	}
	if (!addr)
		return in_memory(s) ? -ENOMEM : -ENOSPC;
	if (in_memory(s))
		h.hot_va = addr + h.hot_off;
	m = &s->rec[i];
	oh = hdr_of(s, m);
	block = at(s, m->addr + oh->relocs_off);
	uint32_t length = in_memory(s) ? h.size : h.code_off;
	uint8_t *buf = build_buffer(s, addr, length);
	uint32_t *addr_of = calloc(h.nimports ? h.nimports : 1, sizeof(uint32_t));
	int ret = buf && addr_of ? 0 : fail(s, -ENOMEM, "out of memory");
	if (!ret) {
		memset(buf, 0xFF, length);
		memcpy(buf, at(s, m->addr), in_memory(s) ? oh->used : length);
	}
	struct build b = relink_build(s, m);
	uint32_t old_base[ELFLOAD_REGIONS] = {m->addr + oh->code_off, oh->hot_va, oh->data_va};
	/* A waiting one moves as it is, linked to what its missing library had, and stays waiting; so
	 * does one whose import is gone. */
	bool as_is = avoid_to && (m->state == APPSTORE_WAITING || m->state == APPSTORE_REBUILD);
	if (!ret && as_is) {
		for (uint32_t k = 0; k < h.nimports; k++)
			addr_of[k] = rd32(at(s, m->addr + oh->code_off + oh->veneers + 8 * k + 4));
	} else if (!ret) {
		ret = import_addresses(s, m, &b, addr_of);
		if (ret == -ENOENT || ret == -EPROTO) {
			m->state = APPSTORE_REBUILD;
			m->broken = true;
		}
	}
	/* The imports again, in their veneers too. */
	for (uint32_t k = 0; in_memory(s) && !ret && k < h.nimports; k++) {
		uint32_t ven[2] = {0xE51FF004u, addr_of[k]};
		memcpy(buf + h.code_off + h.veneers + 8 * k, ven, 8);
	}
	if (!ret && b.waiting) {
		m->state = APPSTORE_WAITING;
		snprintf(m->missing, sizeof(m->missing), "%s", b.missing);
		ret = fail(s, -ENOENT, "%s waits for %s", m->name, b.missing);
	}
	if (!ret && in_memory(s))
		ret = relocate(s, m->name, &h, block, old_base, at(s, m->code + oh->veneers), addr, addr_of,
		        buf, 0, h.used);

	if (!ret) {
		h.seq = s->next_seq++;
		if (!as_is) {
			h.core_id = s->e.core_id;
			memset(buf + h.providers_off, 0, PROVIDERS * sizeof(struct sprovider));
			memcpy(buf + h.providers_off, b.prov, b.nprov * sizeof(struct sprovider));
			h.nproviders = b.nprov;
		}
		/* The new copy and its own state words, erased. */
		memset(buf, 0xFF, HDR_OFF);
		if (in_memory(s))
			ret = write_record(s, addr, buf, &h);
		else {
			const uint8_t *src = at(s, m->code);
			ret = stream_body(s, m->name, &h, buf, addr, old_base, src + oh->veneers, addr_of,
			        flash_read, &src, -1, changes ? &changes : NULL);
		}
	}
	free(addr_of);
	build_buffer_free(s, buf);
	if (changes) {
		if (!ret)
			ret = change_record(s, i, changes);
		free(changes);
		compute_states(s);
		return ret;
	}
	if (ret)
		return ret;
	int n = add_record(s, addr);
	if (n < 0)
		return n;
	ret = retire(s, i);
	compute_states(s);
	return ret;
}

static int move_record(struct appstore *s, unsigned i, uint32_t avoid_from, uint32_t avoid_to) {
	int ret = rewrite(s, i, avoid_from, avoid_to);
	if (!ret)
		s->moved = true;
	return ret;
}

unsigned appstore_stale(const struct appstore *s, uint32_t *bytes) {
	unsigned n = 0;
	*bytes = 0;
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && s->rec[i].kind != APPSTORE_RESOURCES &&
		        s->rec[i].state == APPSTORE_STALE) {
			n++;
			*bytes += s->rec[i].size;
		}
	return n;
}

int appstore_relink(struct appstore *s) {
	return appstore_relink_except(s, NULL);
}

int appstore_relink_except(struct appstore *s, const bool *skip) {
	int first = s->unfinished ? finish_changes(s) : 0;
	uint32_t bytes;
	compute_states(s);
	/* A library may have got back what a module missed. */
	for (unsigned i = 0; i < s->n; i++) {
		struct appstore_module *m = &s->rec[i];
		if (s->live[i] && m->broken && sdk_accepts(s->e.core_version, m)) {
			struct build b = relink_build(s, m);
			m->broken = import_addresses(s, m, &b, NULL) != 0;
		}
	}
	compute_states(s);
	unsigned done = 0, total = appstore_stale(s, &bytes);
	for (unsigned pass = 0; pass < APPSTORE_MAX; pass++) {
		bool any = false;
		compute_states(s);
		for (unsigned i = 0; i < s->n; i++) {
			struct appstore_module *m = &s->rec[i];
			if (!s->live[i] || m->kind == APPSTORE_RESOURCES || m->unfinished)
				continue;
			if (skip && skip[i])
				continue;
			/* Stale modules, and waiting ones whose provider has come. */
			bool waiting_ready = m->state == APPSTORE_WAITING && hdr_of(s, m)->core_id == 0 &&
			                     !missing_provider(s, m->manifest, m->manifest_len,
			                             (char[NAME_FIELD]){0});
			if (m->state != APPSTORE_STALE && !waiting_ready)
				continue;
			if (s->e.in_use && s->e.in_use(s->e.ctx, m))
				continue;
			/* Providers first: a stale library this module uses goes before it. */
			const struct sprovider *pv;
			unsigned np = providers_of(s, m, &pv);
			bool provider_stale = false;
			for (unsigned k = 0; k < np; k++) {
				char name[NAME_FIELD];
				memcpy(name, pv[k].name, NAME_FIELD);
				name[APPSTORE_NAME_MAX] = 0;
				struct appstore_module *p = provider_named(s, name, NULL);
				if (p && p != m && p->state == APPSTORE_STALE)
					provider_stale = true;
			}
			if (provider_stale)
				continue;
			if (s->e.relinking)
				s->e.relinking(s->e.ctx, done < total ? done : total, total);
			done++;
			int ret = rewrite(s, i, 0, 0);
			if (ret && !first)
				first = ret;
			if (!ret)
				any = true;
		}
		if (!any)
			break;
	}
	compute_states(s);
	ungrab(s);
	if (s->e.relinking)
		s->e.relinking(s->e.ctx, total, total);
	return first;
}

/* A module that moved to make room has a new sequence number: what is linked to it is stale. Every
   operation that may allocate ends here, also one that failed. */
static int finish(struct appstore *s, int ret) {
	if (s->moved)
		appstore_relink(s);
	s->moved = false;
	ungrab(s);
	return ret;
}

/* --- Install ---------------------------------------------------------------------------------- */

/* elfload_lookup against these stand-in bases tells a symbol's region and offset (0 means
 * "none", so no region starts at 0). */
#define PROBE_BASE 0x10000000u
static int region_of(uint32_t addr, uint32_t *off) {
	*off = (addr & 0x3FFFFFFFu) - PROBE_BASE;
	return (int)(addr >> 30);
}

static int say(char *why, size_t len, int err, const char *fmt, ...) {
	if (why && len) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(why, len, fmt, ap);
		va_end(ap);
	}
	return err;
}

static int retire_superseded(struct appstore *s, int fresh) {
	for (unsigned i = 0; i < s->n; i++) {
		if ((int)i == fresh || !s->live[i] || !same_identity(&s->rec[i], &s->rec[fresh]))
			continue;
		int ret = retire(s, i);
		if (ret) {
			/* A program error can be reported after the dead word changed.
			 * Roll back only if the old record is still intact. */
			if (dead(s, s->rec[i].addr))
				s->live[i] = 0;
			else
				retire(s, fresh);
			return ret;
		}
	}
	return 0;
}

static int make_way(struct appstore *s, uint32_t size, uint32_t to, const struct build *b);

/* The package may be a local ZIP. Nothing from the source
 * chooses the destination, sequence number, provider table or control words. */
struct binary_input {
	const uint8_t *data;
	size_t left;
};
static int binary_read(void *ctx, void *dst, uint32_t len) {
	struct binary_input *in = ctx;
	if (!len)
		return in->left ? -EBADMSG : 0;
	if (len > in->left)
		return -EBADMSG;
	memcpy(dst, in->data, len);
	in->data += len;
	in->left -= len;
	return 0;
}

/* Include the shared first and last erase blocks, even if the last
 * page only holds padding. Span boundaries are whole erase blocks. */
static uint32_t replacement_end(uint32_t addr, uint32_t size, uint32_t block) {
	return ((addr + size - 1) / block + 1) * block;
}

/* A streaming replacement may grow into adjacent unused space. Never
 * erase a block shared with another live record. Move neighbours as in
 * preflight, checking ownership again before the first destructive write. */
static int prepare_replace(
        struct appstore *s, const struct appstore_part *p, int old, uint32_t limit) {
	uint32_t addr = p->replace_at;
	if (old < 0 || in_memory(s) || s->rec[old].addr != addr ||
	        (!p->over && (!s->rec[old].managed || !p->managed)) ||
	        strcmp(p->bundle, s->rec[old].bundle) || readonly_at(s, addr))
		return -EAGAIN;
	const struct appstore_span *span = &s->f.span[span_of(s, addr)];
	if (addr + p->size > span->start + span->size || addr + p->size > limit)
		return -ENOSPC;
	uint32_t block = span->block, first = addr / block * block;
	uint32_t end = replacement_end(addr, p->size, block);
	if (s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[old]))
		return -EBUSY;
	for (unsigned i = 0; neighbour(s, (unsigned)old, first, end, &i); i++) {
		struct appstore_module *m = &s->rec[i];
		if (s->tomb[i] || m->state != APPSTORE_READY || (s->e.in_use && s->e.in_use(s->e.ctx, m)) ||
		        (m->kind == APPSTORE_LIBRARY && provides(s, m)))
			return -EBUSY;
		int ret = rewrite(s, i, first, end);
		if (ret)
			return ret;
	}
	unsigned i = 0;
	if (neighbour(s, (unsigned)old, first, end, &i))
		return -EBUSY;
	expect(s, (end - first) / block, p->size);
	return 0;
}

/* Where SIZE bytes of a single package go (struct appstore_part, over), or 0: *OVER is OLD when they
 * are written over that record, else -1. Then the old one goes first if only that makes the room,
 * else last, as an unfinished copy beside it may be in the way of the next try. */
static uint32_t place_over(struct appstore *s, const struct appstore_part *part, uint32_t size,
        uint32_t end, int old, const struct build *b, int *over) {
	*over = -1;
	if (old >= 0 && !readonly_at(s, s->rec[old].addr)) {
		struct appstore_part at_old = *part;
		at_old.replace_at = s->rec[old].addr;
		at_old.size = size;
		uint32_t block = s->f.span[span_of(s, at_old.replace_at)].block, moves = 0;
		uint32_t first = at_old.replace_at / block * block;
		for (unsigned i = 0;
		        neighbour(s, (unsigned)old, first, replacement_end(at_old.replace_at, size, block), &i);
		        i++)
			moves += s->rec[i].size;
		/* Moving larger neighbours costs more than another place. */
		if (moves < size && !prepare_replace(s, &at_old, old, end)) {
			*over = old;
			return at_old.replace_at;
		}
	}
	if (make_way(s, size, end, b))
		return 0;
	return allocate(s, size, end, old);
}

static int stream_record(struct appstore *s, const struct appstore_part *part, appstore_read *read,
        void *ctx, uint8_t *meta) {
	uint32_t source;
	int ret = read(ctx, &source, 4);
	if (!ret)
		ret = read(ctx, meta + HDR_OFF, part->meta - HDR_OFF);
	if (ret)
		return ret;
	struct hdr h;
	memcpy(&h, meta + HDR_OFF, sizeof(h));
	if (memcmp(h.magic, MAGIC, 8) ||
	        appstore_crc32(0, &h, offsetof(struct hdr, header_crc)) != h.header_crc || !sane(&h) ||
	        h.size != part->size || memcmp(h.receipt, part->receipt, 16) || h.kind != part->kind ||
	        h.hot_size != part->hot || h.data_size != part->data || h.code_off != part->meta ||
	        h.used > h.size || h.used % 4 || h.kind >= APPSTORE_RESOURCES || h.res_count ||
	        h.nimports > 4096 || h.data_size > 32u * 1024 * 1024 ||
	        h.hot_size > 32u * 1024 * 1024 || h.code_size > h.hot_off - h.code_off ||
	        h.hot_off > h.data_off || h.hot_size > h.data_off - h.hot_off || h.veneers % 4 ||
	        h.nexports > h.code_off / sizeof(struct sexport) ||
	        h.exports_off > h.code_off - h.nexports * sizeof(struct sexport) ||
	        h.veneers > h.code_size || h.nimports > (h.code_size - h.veneers) / 8 ||
	        h.data_off < h.code_off || h.hot_off < h.code_off ||
	        h.strings_off + h.strings_len > h.code_off ||
	        h.manifest_off + h.manifest_len > h.code_off ||
	        h.imports_off + h.imports_len > h.code_off ||
	        h.relocs_off + h.relocs_len > h.code_off ||
	        h.providers_off > h.code_off - PROVIDERS * sizeof(struct sprovider))
		return -ENOEXEC;
	char *names = (char *)meta + h.strings_off, *mf = (char *)meta + h.manifest_off,
	     *imp = (char *)meta + h.imports_off;
	unsigned zeros = 0;
	for (uint32_t i = 0; i < h.strings_len; i++)
		zeros += names[i] == 0;
	if (zeros < 3 || names[h.strings_len - 1] || (h.manifest_len && mf[h.manifest_len - 1]))
		return -ENOEXEC;
	zeros = 0;
	for (uint32_t i = 0; i < h.imports_len; i++)
		zeros += imp[i] == 0;
	if (zeros < 2 * h.nimports || (h.imports_len && imp[h.imports_len - 1]))
		return -ENOEXEC;
	const struct sexport *ex = (const void *)(meta + h.exports_off);
	if (h.exports_off % 4)
		return -ENOEXEC;
	for (uint32_t i = 0; i < h.nexports; i++)
		if (ex[i].region >= ELFLOAD_REGIONS || ex[i].name_off < h.imports_off ||
		        ex[i].name_off >= h.imports_off + h.imports_len)
			return -ENOEXEC;
	const char *version = names + strlen(names) + 1, *bundle = version + strlen(version) + 1;
	struct appstore_module m = {.name = names,
	        .bundle = bundle,
	        .version = version,
	        .kind = (uint8_t)h.kind,
	        .manifest = mf,
	        .manifest_len = h.manifest_len};
	if (strcmp(names, part->name) || strcmp(bundle, part->bundle) ||
	        strcmp(version, part->version) ||
            (appstore_manifest(&m, "launcher", 0) && h.entry_off == ERASED) || !sdk_accepts(s->e.core_version, &m))
		return -EPROTO;
	uint32_t start[3], end[3];
	relocs_layout(h.code_size, h.hot_size, h.data_init, start, end);
	if (h.kind != APPSTORE_RESOURCES && relocs_check(meta + h.relocs_off, h.relocs_len, start, end,
	                                            h.nimports, h.nrel, &h.ncross))
		return -ENOEXEC;
	int old = -1;
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && same_identity(&m, &s->rec[i])) {
			if (part->managed &&
			        (s->rec[i].managed ? strcmp(s->rec[i].bundle, bundle) ||
			                                     elfload_version_cmp(s->rec[i].version, version) > 0
			                           : !appstore_replaceable(s, &s->rec[i], s->e.core_version)))
				return -EEXIST;
			old = (int)i;
		}
	if (old >= 0 && s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[old]))
		return -EBUSY;
	char provider[NAME_FIELD], min[16];
	for (unsigned i = 0; requirement(mf, h.manifest_len, i, provider, min); i++) {
		struct appstore *in;
		struct appstore_module *dep = provider_named(s, provider, &in);
		if (!strcmp(provider, names) || (dep && depends_on(in, dep, names, 0)))
			return -ELOOP;
	}
	uint32_t old_base[3] = {source + h.code_off, h.hot_va, h.data_va};
	h.hot_va = in_memory(s) ? 1 : window_slot(s, true, up(h.hot_size, APPSTORE_PAGE), old);
	h.data_va = window_slot(s, false, up(h.data_size, APPSTORE_PAGE), old);
	if ((h.hot_size && !h.hot_va) || (h.data_size && !h.data_va))
		return -ENOSPC;
	struct build b = {
	        .s = s, .kind = (int)h.kind, .firmware = appstore_manifest(&m, "firmware", 0) != NULL};
	uint32_t *symbols = calloc(1, 12 * h.nimports + 4);
	if (!symbols)
		return -ENOMEM;
	uint8_t *ven = (uint8_t *)(symbols + h.nimports);
	if (h.nimports)
		ret = read(ctx, ven, 8 * h.nimports);
	if (!ret)
		ret = imports(s, &m, &b, symbols, &h, imp);
	char missing[NAME_FIELD];
	if (!ret && missing_provider(s, mf, h.manifest_len, missing)) {
		if (!strcmp(missing, "core"))
			ret = -ENOSYS;
		b.waiting = true;
	}
	if (!ret && part->managed && b.waiting)
		ret = -ENOENT;
	if (!ret) {
		h.managed = part->managed || s->e.managed;
		h.core_id = b.waiting ? 0 : s->e.core_id;
		memcpy(meta + h.providers_off, b.prov, sizeof(b.prov));
		h.nproviders = b.nprov;
		uint32_t end = reach_end(s, h.hot_va, h.hot_size);
		/* A local ZIP has already passed its CRC and its bytes are in RAM.
		 * Compare the relocated image to spare unchanged erase blocks on disk
		 * installs. The network path always writes a fresh record. */
		uint8_t *buf = NULL;
		bool in_place = false;
		uint32_t addr = 0;
		int over = -1;
		if (read == binary_read && old >= 0 && !in_memory(s) && h.size <= s->rec[old].size &&
		        s->rec[old].addr + h.size <= end && !readonly_at(s, s->rec[old].addr)) {
			const struct binary_input *input = ctx;
			if (input->left == h.used - h.code_off && (buf = malloc(h.used))) {
				addr = s->rec[old].addr;
				memcpy(buf, meta, h.code_off);
				memcpy(buf + h.code_off, input->data, input->left);
				ret = relocate(s, names, &h, meta + h.relocs_off, old_base, ven, addr, symbols, buf,
				        0, h.used);
				for (uint32_t k = 0; !ret && k < h.nimports; k++)
					memcpy(buf + h.code_off + h.veneers + 8 * k + 4, &symbols[k], 4);
				const struct hdr *was = hdr_of(s, &s->rec[old]);
				if (!ret && was->used == h.used && !memcmp(was->receipt, h.receipt, 16) &&
				        !memcmp(buf + META_OFF, at(s, addr + META_OFF), h.used - META_OFF)) {
					s->kept[old] = 1;
					free(buf);
					free(symbols);
					return 0;
				}
				struct part parts[] = {
				        {0, h.code_off, NULL}, {h.code_off, h.used - h.code_off, buf + h.code_off}};
				in_place = !ret && update_in_place(s, (unsigned)old, h.size, parts, 2);
				if (!in_place) {
					free(buf);
					buf = NULL;
				}
			}
		}
		if (!ret && part->replace_at) {
			addr = part->replace_at;
			ret = prepare_replace(s, part, old, end);
			over = old;
		} else if (!ret && part->over) {
			s->error[0] = 0;
			if (!(addr = place_over(s, part, h.size, end, old, &b, &over)))
				ret = -ENOSPC;
		} else if (!ret && !in_place) {
			if (!part->managed)
				ret = make_way(s, h.size, end, &b);
			if (!ret && !(addr = allocate(s, h.size, end, old)))
				ret = in_memory(s) ? -ENOMEM : -ENOSPC;
		}
		if (!ret) {
			step(s, APPSTORE_STEP_WRITE);
			s->finish_step = true;
			if (in_place) {
				h.seq = s->next_seq++;
				ret = write_over(s, (unsigned)old, buf, &h);
				free(buf);
			} else if (in_memory(s)) {
				buf = build_buffer(s, addr, h.size);
				memcpy(buf, meta, h.code_off);
				h.hot_va = addr + h.hot_off;
				ret = read(ctx, buf + h.code_off, h.used - h.code_off);
				if (!ret)
					ret = read(ctx, NULL, 0);
				if (!ret)
					ret = relocate(s, names, &h, meta + h.relocs_off, old_base, ven, addr, symbols,
					        buf, 0, h.used);
				if (!ret) {
					for (uint32_t k = 0; k < h.nimports; k++)
						memcpy(buf + h.code_off + h.veneers + 8 * k + 4, &symbols[k], 4);
					h.seq = s->next_seq++;
					ret = write_record(s, addr, buf, &h);
				}
			} else
				ret = stream_body(
				        s, names, &h, meta, addr, old_base, ven, symbols, read, ctx, over, NULL);
			s->finish_step = false;
			if (!ret) {
				int fresh = add_record(s, addr);
				ret = fresh < 0 ? fresh : retire_superseded(s, fresh);
				compute_states(s);
			}
		}
	}
	free(symbols);
	return ret;
}

int appstore_stream(
        struct appstore *s, const struct appstore_part *part, appstore_read *read, void *ctx) {
	if (part->meta < APPSTORE_PAGE || part->meta % APPSTORE_PAGE || part->meta > part->size ||
	        part->size > 32u * 1024 * 1024 || part->size % APPSTORE_PAGE ||
	        (!part->replace_at && record_slot(s) >= APPSTORE_MAX))
		return -EINVAL;
	uint8_t *meta = malloc(part->meta);
	if (!meta)
		return -ENOMEM;
	int ret = stream_record(s, part, read, ctx, meta);
	if (ret && part->over)
		compute_states(s);
	free(meta);
	return finish(s, ret);
}

/* The wire record starts at the source address, followed by the stored
 * header (without the NOR control page), metadata, veneers and body. */
int appstore_bin_head(const void *bin, size_t got, size_t len, struct appstore_part *p) {
	const uint8_t *data = bin;
	struct hdr h;
	if (got < 4 + sizeof(h))
		return -ENOEXEC;
	memcpy(&h, data + 4, sizeof(h));
	if (memcmp(h.magic, MAGIC, 8) || h.used > h.size || h.size > 32u * 1024 * 1024 ||
	        h.nimports > 4096 || h.code_off < APPSTORE_PAGE || h.code_off % APPSTORE_PAGE ||
	        h.kind >= APPSTORE_RESOURCES || !sane(&h) ||
	        h.strings_off + h.strings_len > h.code_off ||
	        h.manifest_off + h.manifest_len > h.code_off ||
	        got < 4 + (size_t)(h.strings_off - HDR_OFF) + h.strings_len ||
	        len != 4 + h.used - HDR_OFF + 8 * h.nimports ||
	        h.header_crc != appstore_crc32(0, &h, offsetof(struct hdr, header_crc)))
		return -ENOEXEC;
	const char *v = (const char *)data + 4 + (h.strings_off - HDR_OFF);
	const char *end = v + h.strings_len;
	*p = (struct appstore_part){.size = h.size,
	        .hot = h.hot_size,
	        .data = h.data_size,
	        .meta = h.code_off,
	        .kind = h.kind};
	char *fields[] = {p->name, p->version, p->bundle};
	size_t sizes[] = {sizeof(p->name), sizeof(p->version), sizeof(p->bundle)};
	for (unsigned i = 0; i < 3; i++) {
		const char *zero = memchr(v, 0, (size_t)(end - v));
		if (!zero || zero == v || (size_t)(zero - v) >= sizes[i] ||
		        memchr(v, '/', (size_t)(zero - v)))
			return -ENOEXEC;
		strcpy(fields[i], v);
		v = zero + 1;
	}
	memcpy(p->receipt, h.receipt, sizeof(p->receipt));
	return 0;
}

int appstore_bin_info(const void *bin, size_t len, struct appstore_part *p, const char **manifest,
        uint32_t *mlen) {
	const uint8_t *data = bin;
	struct hdr h;
	int ret = appstore_bin_head(bin, len, len, p);
	if (ret)
		return ret;
	memcpy(&h, data + 4, sizeof(h));
	if (manifest && mlen) {
		*manifest = (const char *)data + 4 + (h.manifest_off - HDR_OFF);
		*mlen = h.manifest_len;
		if (!*mlen || (*manifest)[*mlen - 1])
			return -ENOEXEC;
	}
	return 0;
}

int appstore_binary(struct appstore *s, const void *bin, size_t len, const char *bundle) {
	s->error[0] = 0;
	struct appstore_part part;
	int ret = appstore_bin_info(bin, len, &part, NULL, NULL);
	if (ret || strcmp(part.bundle, bundle))
		return -ENOEXEC;
	struct binary_input in = {bin, len};
	ret = appstore_stream(s, &part, binary_read, &in);
	if (!ret) {
		strcpy(s->installed, part.name);
		appstore_relink(s);
	}
	return ret;
}

void appstore_replacing(
        struct appstore *s, const char (*bundles)[APPSTORE_NAME_MAX + 1], unsigned n) {
	s->replacing = bundles;
	s->nreplacing = n;
	s->replace_before = s->next_seq;
	memset(s->kept, 0, sizeof(s->kept));
}

static void simulate_drop(struct appstore *s, struct space *sp, unsigned i) {
	s->live[i] = s->tomb[i] = 0;
	memset(sp->status + page_index(sp, s->rec[i].addr), PAGE_USED, s->rec[i].size / APPSTORE_PAGE);
}

/* An old copy that its package's install may lose already; B links to none of its symbols. */
static bool replaceable(const struct appstore *s, unsigned i, const struct build *b) {
	const struct appstore_module *m = &s->rec[i];
	if (!s->live[i] || s->kept[i] || m->seq >= s->replace_before || readonly_at(s, m->addr) ||
	        (s->e.in_use && s->e.in_use(s->e.ctx, m)))
		return false;
	for (unsigned k = 0; b && k < b->nprov; k++)
		if (!strncmp(b->prov[k].name, m->name, NAME_FIELD))
			return false;
	for (unsigned k = 0; k < s->nreplacing; k++)
		if (!strcmp(m->kind == APPSTORE_RESOURCES ? m->name : m->bundle, s->replacing[k]))
			return true;
	return false;
}

/* Before allocate(): the packages being replaced go when SIZE bytes have no run of pages and would
 * have one without them, maybe after others moved. If that wouldn't help they stay: a user who only
 * wanted an update must not lose the app. */
static int make_way(struct appstore *s, uint32_t size, uint32_t to, const struct build *b) {
	if (!s->nreplacing || in_memory(s))
		return 0;
	struct space sp;
	int ret = space_init(s, &sp, 0, 0);
	if (ret)
		return ret;
	bool gone[APPSTORE_MAX] = {false}, helps = false;
	if (!find_run(s, &sp, size, to, NULL)) {
		uint32_t end;
		for (unsigned i = 0; i < s->n; i++)
			if ((gone[i] = replaceable(s, i, b)))
				simulate_drop(s, &sp, i);
		helps = find_run(s, &sp, size, to, NULL) || movable_window(s, &sp, size, to, -1, ~0u, &end);
		for (unsigned i = 0; i < s->n; i++)
			if (gone[i])
				s->live[i] = 1;
	}
	space_free(&sp);
	for (unsigned i = 0; i < s->n && helps && !ret; i++)
		if (gone[i])
			ret = retire(s, i);
	compute_states(s);
	return ret;
}

/* What an install makes of a module's file, beside its linked bytes. */
struct shape {
	const char *name, *version, *bundle;
	uint32_t strings_len, nexports, relocs_len;
	uint32_t data_va, data_size, data_init, hot_va;
	struct layout l;
};

/* The header (without its sequence number and CRCs) in B and the tables, before the code, in BUF. */
static int describe(struct build *b, const struct elfload *m, const struct shape *sh, uint8_t *buf,
        char *why, size_t why_len) {
	const struct layout *l = &sh->l;
	struct hdr *h = &b->h;
	memset(h, 0, sizeof(*h));
	memcpy(h->magic, MAGIC, 8);
	h->size = l->size;
	h->used = l->used;
	h->kind = (uint32_t)b->kind;
	h->managed = b->s->e.managed;
	memcpy(h->receipt, b->s->e.receipt, 16);
	h->core_id = b->waiting ? 0 : b->s->e.core_id;
	h->data_va = sh->data_va;
	h->data_size = sh->data_size;
	h->hot_va = sh->hot_va;
	h->hot_size = m->size[ELFLOAD_HOT];
	h->entry_off = ERASED;
	uint32_t probe_base[ELFLOAD_REGIONS] = {PROBE_BASE, 0x40000000u + PROBE_BASE, 0x80000000u + PROBE_BASE};
	const char *entry = elfload_manifest(m, "entry", 0);
	if (entry && *entry) {
		uint32_t a = elfload_lookup(m, probe_base, entry);
		if (!a)
			return say(why, why_len, -ENOEXEC, "%s: no entry %s", sh->name, entry);
		uint32_t off;
		h->entry_region = (uint32_t)region_of(a, &off);
		h->entry_off = off;
	}
	const char *stack = elfload_manifest(m, "stack", 0);
	h->stack = stack ? (uint32_t)strtoul(stack, NULL, 10) : 0;
	h->code_off = l->code;
	h->code_size = m->size[ELFLOAD_CODE];
	h->hot_off = l->hot;
	h->data_off = l->data;
	h->data_init = sh->data_init;
	h->veneers = m->veneers;
	h->nimports = m->nimports;
	h->strings_off = l->strings;
	h->strings_len = sh->strings_len;
	h->manifest_off = l->manifest;
	h->manifest_len = (uint32_t)m->manifest_len;
	h->imports_off = l->imports;
	h->imports_len = (uint32_t)(m->imports_len + m->exports_len);
	h->exports_off = l->exports;
	h->nexports = sh->nexports;
	h->providers_off = l->providers;
	h->nproviders = b->nprov;
	h->relocs_off = l->relocs;
	h->relocs_len = sh->relocs_len;
	h->res_off = l->res;
	uint32_t o = put(buf, l->strings, sh->name, (uint32_t)strlen(sh->name) + 1);
	o = put(buf, o, sh->version, (uint32_t)strlen(sh->version) + 1);
	put(buf, o, sh->bundle, (uint32_t)strlen(sh->bundle) + 1);
	put(buf, l->manifest, m->manifest, (uint32_t)m->manifest_len);
	put(buf, l->imports, m->imports, (uint32_t)m->imports_len);
	/* The export names follow the imports. */
	uint32_t names_at = l->imports + (uint32_t)m->imports_len;
	if (m->exports_len)
		put(buf, names_at, m->exports, (uint32_t)m->exports_len);
	memcpy(buf + l->providers, b->prov, b->nprov * sizeof(struct sprovider));
	relocs_encode(b->site, b->nsite, buf + l->relocs);
	uint32_t start[ELFLOAD_REGIONS], region_end[ELFLOAD_REGIONS];
	relocs_layout(h->code_size, h->hot_size, h->data_init, start, region_end);
	if (relocs_check(buf + l->relocs, sh->relocs_len, start, region_end, h->nimports, h->nrel,
	            &h->ncross))
		return say(why, why_len, -EIO, "%s: its relocations don't encode", sh->name);
	struct sexport *ex = (struct sexport *)(void *)(buf + l->exports);
	uint32_t k = 0;
	for (const char *p = m->exports; p && p < m->exports + m->exports_len; p += strlen(p) + 1, k++) {
		uint32_t a = elfload_lookup(m, probe_base, p);
		uint32_t off;
		if (!a)
			return say(why, why_len, -ENOEXEC, "%s doesn't define its export %s", sh->name, p);
		ex[k].name_off = names_at + (uint32_t)(p - m->exports);
		ex[k].region = (uint32_t)region_of(a, &off);
		ex[k].off = off;
	}
	return 0;
}

/* Whether OLD, installed, is byte for byte the record of the module that B linked for OLD's place
 * into CODE, HOT and DATA. */
static bool unchanged(struct build *b, const struct elfload *m, const struct shape *sh,
        const struct appstore_module *old, const uint8_t *code, const uint8_t *hot,
        const uint8_t *data) {
	const struct appstore *s = b->s;
	struct hdr was = *hdr_of(s, old);
	const struct layout *l = &sh->l;
	if (was.used != l->used || was.code_off != l->code || was.code_size != m->size[ELFLOAD_CODE])
		return false;
	uint8_t *buf = calloc(1, l->code);
	bool same = buf && !describe(b, m, sh, buf, NULL, 0);
	/* Its libraries may have been installed again: the code says whether that matters. */
	const struct sprovider *pv;
	unsigned np = providers_of(s, old, &pv);
	for (unsigned k = 0; same && k < b->nprov && k < np; k++)
		((struct sprovider *)(void *)(buf + l->providers))[k].seq = pv[k].seq;
	was.seq = was.stamp = was.body_crc = was.header_crc = 0;
	if (was.size > l->size) /* write_over() leaves a record the pages it had */
		was.size = l->size;
	same = same && !memcmp(&b->h, &was, sizeof(was)) &&
	       !memcmp(buf + META_OFF, at(s, old->addr + META_OFF), l->code - META_OFF) &&
	       !memcmp(code, at(s, old->code), m->size[ELFLOAD_CODE]) &&
	       !memcmp(hot, at(s, old->hot), m->size[ELFLOAD_HOT]) &&
	       !memcmp(data, at(s, old->data), sh->data_init);
	free(buf);
	return same;
}

static int install(struct appstore *s, const void *elf, size_t len, const char *bundle, char *why,
        size_t why_len) {
	step(s, APPSTORE_STEP_CHECK);
	struct elfload *m = calloc(1, sizeof(*m));
	struct build b = {.s = s};
	uint8_t *buf = NULL;
	int ret = 0;
	if (!m)
		return say(why, why_len, -ENOMEM, "out of memory");
	if (elfload_parse(m, elf, len)) {
		ret = say(why, why_len, -ENOEXEC, "not an FW89 module: %s", m->error);
		goto out;
	}
	const char *name = elfload_manifest(m, "name", 0);
	const char *version = elfload_manifest(m, "version", 0);
	const char *kind = elfload_manifest(m, "kind", 0);
	if (!sdk_accepts(s->e.core_version, &(struct appstore_module){.kind = kind && !strcmp(kind, "ui") ? APPSTORE_UI : 0,
                                            .manifest = m->manifest,
	                                            .manifest_len = (uint32_t)m->manifest_len})) {
		ret = say(
		        why, why_len, -ENOSYS, "%s requires a different FW89 SDK", name ? name : "module");
		goto out;
	}
	b.firmware = elfload_manifest(m, "firmware", 0) != NULL;
	b.kind = !kind                      ? 0
	       : !strcmp(kind, "console")   ? APPSTORE_CONSOLE
	       : !strcmp(kind, "ui")        ? APPSTORE_UI
	       : !strcmp(kind, "library")   ? APPSTORE_LIBRARY
	                                    : 0;
	if (!name || !version || !b.kind || strlen(name) > APPSTORE_NAME_MAX || !*name ||
	        strchr(name, '/')) {
		ret = say(why, why_len, -ENOEXEC, "not an FW89 module (no name, version or kind)");
		goto out;
	}
	if (!bundle)
		bundle = name;
	if (strlen(bundle) > APPSTORE_NAME_MAX || strchr(bundle, '/')) {
		ret = say(why, why_len, -EINVAL, "bad package name %s", bundle);
		goto out;
	}
	/* What it replaces must not be running; what it needs must not need it. */
	struct appstore_module *old = live_named(s, name, false);
	if (old && s->e.in_use && s->e.in_use(s->e.ctx, old)) {
		ret = say(why, why_len, -EBUSY, "%s is running: close it first", name);
		goto out;
	}
	char provider[NAME_FIELD], min[16];
	for (unsigned i = 0; requirement(m->manifest, (uint32_t)m->manifest_len, i, provider, min); i++) {
		struct appstore *in;
		struct appstore_module *p = provider_named(s, provider, &in);
		if (!strcmp(provider, name) || (p && depends_on(in, p, name, 0))) {
			ret = say(why, why_len, -ELOOP, "%s and %s need each other", name, provider);
			goto out;
		}
	}
	char gone[NAME_FIELD];
	if (missing_provider(s, m->manifest, (uint32_t)m->manifest_len, gone)) {
		if (!strcmp(gone, "core")) {
			ret = say(why, why_len, -ENOSYS, "%s needs a newer FW89", name);
			goto out;
		}
		b.waiting = true;
		snprintf(b.missing, sizeof(b.missing), "%s", gone);
	}

	/* A first link at stand-in addresses counts the relocations, finds every error and how much
	 * of .data must be stored. */
	uint32_t strings_len = (uint32_t)(strlen(name) + strlen(version) + strlen(bundle) + 3);
	uint32_t nexports = 0;
	for (const char *p = m->exports; p && p < m->exports + m->exports_len; p += strlen(p) + 1)
		nexports++;
	/* In words, as the record stores its initialised part: the last ones padded with zeros. */
	uint32_t data_size = up(m->size[ELFLOAD_DATA], 4);
	int except = old ? (int)(old - s->rec) : -1;
	uint32_t data_va = window_slot(s, false, up(data_size, APPSTORE_PAGE), except);
	/* In memory hot code stays in the record: the hot window is out of its branches' reach. */
	uint32_t code_at = in_memory(s) ? s->e.data_window : s->f.nspans ? s->f.span[0].start : 0;
	uint32_t hot_va = in_memory(s)
	                          ? code_at + up(m->size[ELFLOAD_CODE], APPSTORE_PAGE)
	                          : window_slot(s, true, up(m->size[ELFLOAD_HOT], APPSTORE_PAGE), except);
	if ((data_size && !data_va) || (m->size[ELFLOAD_HOT] && !hot_va)) {
		ret = say(why, why_len, -ENOSPC, "%s: no room for its variables", name);
		goto out;
	}
	if (!s->f.nspans && !in_memory(s)) {
		ret = say(why, why_len, -ENOSPC, "there is no apps area");
		goto out;
	}
	uint32_t end = reach_end(s, hot_va, m->size[ELFLOAD_HOT]);
	uint32_t scratch = m->size[ELFLOAD_CODE] ? m->size[ELFLOAD_CODE] : 1;
	/* In memory the record takes this buffer's place once it is freed: with the room it needs
	 * for the rest, or it finds the heap cut up right behind the code. */
	if (in_memory(s))
		scratch += m->size[ELFLOAD_HOT] + scratch / 8 + 2 * APPSTORE_PAGE;
	uint8_t *code = malloc(scratch);
	uint8_t *hot = malloc(m->size[ELFLOAD_HOT] ? m->size[ELFLOAD_HOT] : 1);
	/* Without the .bss: FFmpeg's 700 KB wouldn't fit in memory beside its file and its code. */
	uint32_t data_init = up(m->data_stored, 4);
	uint8_t *data = calloc(1, data_init ? data_init : 1);
	struct elfload_link link = {.resolve = link_resolve,
	        .reloc = link_reloc,
	        .ctx = &b,
	        .abi = s->e.abi,
	        .abi_count = s->e.abi_count,
	        .direct = 1,
	        .no_bss = 1};
	link.base[ELFLOAD_CODE] = code_at;
	link.base[ELFLOAD_HOT] = hot_va;
	link.base[ELFLOAD_DATA] = data_va;
	/* An installed copy with room for the same variables may be the same module: this link is then
	 * for its place, to compare. */
	bool compare = old && !in_memory(s) && old->addr + old->size <= record_end(s, old) &&
	               data_size == old->data_size &&
	               m->size[ELFLOAD_HOT] == old->hot_size &&
	               (old->state == APPSTORE_READY || old->state == APPSTORE_WAITING);
	if (compare) {
		b.waiting = false;
		link.base[ELFLOAD_CODE] = old->code;
		link.base[ELFLOAD_HOT] = old->hot_va;
		link.base[ELFLOAD_DATA] = old->data_va;
	}
	link.dst[ELFLOAD_CODE] = code;
	link.dst[ELFLOAD_HOT] = hot;
	link.dst[ELFLOAD_DATA] = data;
	if (!code || !hot || !data)
		ret = say(why, why_len, -ENOMEM, "%s: not enough memory to install (%lu KiB)", name,
		        (unsigned long)((m->size[ELFLOAD_CODE] + m->size[ELFLOAD_HOT] + data_init) / 1024 + 1));
	uint32_t region_end[ELFLOAD_REGIONS];
	relocs_layout(m->size[ELFLOAD_CODE], m->size[ELFLOAD_HOT], 0, b.start, region_end);
	b.collect = true;
	if (!ret) {
		ret = elfload_link(m, &link);
		if (!ret)
			ret = b.err;
		if (ret)
			ret = say(why, why_len, ret, "%s can't be installed: %s", name,
			        b.err ? "out of memory" : m->error);
	}
	while (!ret && data_init >= 4 && data_init > b.data_reloc_end && rd32(data + data_init - 4) == 0)
		data_init -= 4;
	struct shape sh = {.name = name, .version = version, .bundle = bundle, .strings_len = strings_len,
	        .nexports = nexports, .data_size = data_size, .data_init = data_init};
	struct layout l = {0};
	uint32_t relocs_len = ret ? 0 : (uint32_t)relocs_encode(b.site, b.nsite, NULL);
	uint32_t old_code = compare ? old->code - old->addr : 0;
	if (!ret)
		plan(&l, strings_len, (uint32_t)m->manifest_len,
		        (uint32_t)(m->imports_len + m->exports_len), nexports, relocs_len, 0,
		        m->size[ELFLOAD_CODE], m->size[ELFLOAD_HOT], data_init, 0, old_code);
	sh.l = l;
	sh.relocs_len = relocs_len;
	bool keep_old = false, in_place = false;
	if (!ret && compare) {
		sh.data_va = old->data_va;
		sh.hot_va = old->hot_va;
		keep_old = unchanged(&b, m, &sh, old, code, hot, data);
		const struct part part[] = {{0, l.code, NULL}, {l.code, m->size[ELFLOAD_CODE], code},
		        {l.hot, m->size[ELFLOAD_HOT], hot}, {l.data, data_init, data}};
		if (!keep_old && l.code == old_code) {
			step(s, APPSTORE_STEP_ROOM);
			in_place = update_in_place(s, (unsigned)except, l.size, part, 4);
		}
	}
	if (keep_old) {
		s->kept[old - s->rec] = 1;
		free(code);
		free(hot);
		free(data);
		goto installed;
	}
	/* The real link goes straight into the record: a big library doesn't fit twice. */
	free(code);
	free(hot);
	uint32_t addr = 0;
	if (in_place) {
		addr = s->rec[except].addr;
		hot_va = sh.hot_va;
		data_va = sh.data_va;
	} else if (!ret) {
		step(s, APPSTORE_STEP_ROOM);
		if ((ret = make_way(s, l.size, end, &b)) != 0)
			ret = say(why, why_len, ret, "%s: %s", name, s->error);
		else
			addr = allocate(s, l.size, end, -1);
	}
	if (!ret && !addr)
		ret = say(why, why_len, in_memory(s) ? -ENOMEM : -ENOSPC, "%s doesn't fit: %s", name,
		        s->error);
	if (!ret) {
		step(s, APPSTORE_STEP_LINK);
		buf = build_buffer(s, addr, l.size);
		if (!buf)
			ret = say(why, why_len, -ENOMEM, "%s: not enough memory to install (%lu KiB)", name,
			        (unsigned long)(l.size / 1024));
	}
	if (!ret) {
		/* The real link, at the record's place. */
		memset(buf, 0xFF, l.size);
		memset(buf + META_OFF, 0, l.used - META_OFF);
		b.collect = false;
		b.nprov = 0;
		b.waiting = false;
		b.missing[0] = 0;
		link.base[ELFLOAD_CODE] = addr + l.code;
		link.base[ELFLOAD_HOT] = hot_va;
		link.base[ELFLOAD_DATA] = data_va;
		if (in_memory(s))
			link.base[ELFLOAD_HOT] = hot_va = addr + l.hot;
		link.dst[ELFLOAD_CODE] = buf + l.code;
		link.dst[ELFLOAD_HOT] = buf + l.hot;
		ret = elfload_link(m, &link);
		if (!ret)
			ret = b.err;
		if (ret)
			ret = say(why, why_len, ret, "%s can't be installed: %s", name, m->error);
	}
	if (!ret)
		memcpy(buf + l.data, data, data_init);
	free(data);
	if (ret)
		goto out;
	old = live_named(s, name, false);

	sh.data_va = data_va;
	sh.hot_va = hot_va;
	ret = describe(&b, m, &sh, buf, why, why_len);
	if (ret)
		goto out;
	b.h.seq = s->next_seq++;
	step(s, APPSTORE_STEP_WRITE);
	s->finish_step = true;
	ret = in_place ? write_over(s, (unsigned)except, buf, &b.h) : write_record(s, addr, buf, &b.h);
	s->finish_step = false;
	if (ret) {
		ret = say(why, why_len, ret, "%s: %s", name, s->error);
		goto out;
	}
	int fresh = add_record(s, addr);
	if (fresh < 0) {
		ret = say(why, why_len, fresh, "%s", s->error);
		goto out;
	}
	ret = retire_superseded(s, fresh);
	compute_states(s);
	if (ret) {
		ret = say(why, why_len, ret, "%s", s->error);
		goto out;
	}
installed:
	/* Modules waiting for this one, and users of the copy it replaced. */
	appstore_relink(s);
	const struct appstore_module *now = appstore_find(s, name);
	snprintf(s->installed, sizeof(s->installed), "%s", name);
	if (now && now->state == APPSTORE_WAITING)
		say(why, why_len, 0, "%s installed, waiting for %s", name, now->missing);
	else
		say(why, why_len, 0, "%s %s installed", name, version);
out:
	build_buffer_free(s, buf);
	free(b.site);
	free(m);
	return ret;
}

int appstore_install(struct appstore *s, const void *elf, size_t len, const char *bundle,
        char *why, size_t why_len) {
	return finish(s, install(s, elf, len, bundle, why, why_len));
}

static int remove_record(struct appstore *s, unsigned i);

/* Whether the installed files are these. */
static bool same_files(const struct appstore *s, const struct appstore_module *old, unsigned count,
        const char *const names[], const void *const data[], const uint32_t lens[]) {
	bool same = old->res_count == count;
	for (unsigned i = 0; same && i < count; i++) {
		const uint8_t *bytes;
		uint32_t len;
		const char *name = appstore_resource_at(s, old, i, &bytes, &len);
		same = name && !strcmp(name, names[i]) && len == lens[i] && !memcmp(bytes, data[i], len);
	}
	return same;
}

static int install_resources(struct appstore *s, const char *bundle, unsigned count,
        const char *const names[], const void *const data[], const uint32_t lens[], char *why,
        size_t why_len, const struct appstore_part *part_info, appstore_read *reader, void *ctx) {
	if (!bundle || !*bundle || strlen(bundle) > APPSTORE_NAME_MAX)
		return say(why, why_len, -EINVAL, "bad package name");
	int old = -1;
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && is_resources(&s->rec[i]) && !strcmp(s->rec[i].name, bundle))
			old = (int)i;
	/* make_way() may have retired the writable files to fit a module. Without a
	 * tombstone the flasher's copy would then return on the next mount. */
	if (!count && old < 0) {
		for (unsigned i = 0; i < s->n; i++) {
			const struct appstore_module *m = &s->rec[i];
			if (s->tomb[i] && is_resources(m) && !strcmp(m->name, bundle))
				return 0;
			if (m->kind == APPSTORE_RESOURCES && readonly_at(s, m->addr) &&
			        !strcmp(m->name, bundle))
				old = (int)i;
		}
	}
	if (!count) {
		int ret = old < 0 ? 0 : remove_record(s, (unsigned)old);
		return ret ? say(why, why_len, ret, "%s", s->error) : 0;
	}
	if (in_memory(s))
		old = -1;
	if (!reader && old >= 0 && same_files(s, &s->rec[old], count, names, data, lens))
		return say(why, why_len, 0, "%s's files installed", bundle);
	uint32_t names_len = 0, bytes = 0;
	for (unsigned i = 0; i < count; i++) {
		names_len += (uint32_t)strlen(names[i]) + 1;
		bytes += up(lens[i], 4);
	}
	uint32_t strings_len = (uint32_t)(strlen(bundle) * 2 + 2 + 2) + names_len;
	struct layout l;
	uint32_t old_data = !reader && old >= 0 ? hdr_of(s, &s->rec[old])->code_off : 0;
	plan(&l, strings_len, 0, 0, 0, 0, count * (uint32_t)sizeof(struct sres), 0, 0, 0, bytes, old_data);
	if (reader && !part_info->over && (in_memory(s) || l.code != part_info->meta || l.size != part_info->size ||
	                      (old >= 0 && part_info->managed &&
	                              !appstore_replaceable(s, &s->rec[old], s->e.core_version))))
		return -EPROTO;
	bool in_place = false;
	struct part *part = old >= 0 && l.code == old_data ? malloc((count + 1) * sizeof(*part)) : NULL;
	if (part) {
		part[0] = (struct part){0, l.code, NULL};
		uint32_t o = l.data;
		for (unsigned i = 0; i < count; o += up(lens[i], 4), i++)
			part[i + 1] = (struct part){o, lens[i], data[i]};
		in_place = update_in_place(s, (unsigned)old, l.size, part, count + 1);
		free(part);
	}
	bool replace = reader && part_info->replace_at, single = reader && part_info->over;
	int way = replace              ? prepare_replace(s, part_info, old, NO_END)
	          : in_place || single ? 0
	                               : make_way(s, l.size, NO_END, NULL);
	if (way)
		return say(why, why_len, way, "%s", s->error);
	int over = replace ? old : -1;
	uint32_t addr = single                ? place_over(s, part_info, l.size, NO_END, old, NULL, &over)
	                : in_place || replace ? s->rec[old].addr
	                                      : allocate(s, l.size, NO_END, -1);
	if (!addr)
		return say(why, why_len, in_memory(s) ? -ENOMEM : -ENOSPC, "%s's files don't fit: %s", bundle,
		        s->error);
	uint8_t *buf = build_buffer(s, addr, reader ? l.code : l.size);
	if (!buf)
		return say(why, why_len, -ENOMEM, "out of memory");
	memset(buf, 0xFF, reader ? l.code : l.size);
	memset(buf + META_OFF, 0, (reader ? l.code : l.used) - META_OFF);
	uint32_t o = put(buf, l.strings, bundle, (uint32_t)strlen(bundle) + 1);
	o = put(buf, o, "1", 2);
	o = put(buf, o, bundle, (uint32_t)strlen(bundle) + 1);
	struct sres *dir = (struct sres *)(void *)(buf + l.res);
	uint32_t at_bytes = l.data;
	for (unsigned i = 0; i < count; i++) {
		dir[i].name_off = o;
		o = put(buf, o, names[i], (uint32_t)strlen(names[i]) + 1);
		dir[i].off = at_bytes;
		dir[i].len = lens[i];
		if (!reader)
			memcpy(buf + at_bytes, data[i], lens[i]);
		at_bytes += up(lens[i], 4);
	}
	struct hdr h;
	memset(&h, 0, sizeof(h));
	memcpy(h.magic, MAGIC, 8);
	h.seq = s->next_seq++;
	h.size = l.size;
	h.used = l.used;
	h.kind = APPSTORE_RESOURCES;
	h.managed = reader ? part_info->managed : s->e.managed;
	memcpy(h.receipt, reader ? part_info->receipt : s->e.receipt, 16);
	h.entry_off = ERASED;
	h.strings_off = l.strings;
	h.strings_len = strings_len;
	h.manifest_off = l.manifest;
	h.imports_off = l.imports;
	h.exports_off = l.exports;
	h.providers_off = l.providers;
	h.relocs_off = l.relocs;
	h.code_off = l.code;
	h.hot_off = l.hot;
	h.data_off = l.data;
	h.res_off = l.res;
	h.res_count = count;
	int ret = reader     ? stream_body(s, bundle, &h, buf, addr, NULL, NULL, NULL, reader, ctx,
                               over, NULL)
	          : in_place ? write_over(s, (unsigned)old, buf, &h)
	                     : write_record(s, addr, buf, &h);
	build_buffer_free(s, buf);
	if (ret)
		return say(why, why_len, ret, "%s: %s", bundle, s->error);
	int fresh = add_record(s, addr);
	if (fresh < 0)
		return say(why, why_len, fresh, "%s", s->error);
	ret = retire_superseded(s, fresh);
	if (ret)
		return say(why, why_len, ret, "%s", s->error);
	return say(why, why_len, 0, "%s's files installed", bundle);
}

int appstore_install_resources(struct appstore *s, const char *bundle, unsigned count,
        const char *const names[], const void *const data[], const uint32_t lens[], char *why,
        size_t why_len) {
	return finish(s,
	        install_resources(s, bundle, count, names, data, lens, why, why_len, NULL, NULL, NULL));
}

int appstore_stream_files(struct appstore *s, const struct appstore_part *part, unsigned count,
        const char *const names[], const uint32_t lens[], appstore_read *read, void *ctx) {
	if (!count || count > APPSTORE_PKG_FILES)
		return -EINVAL;
	for (unsigned i = 0; i < count; i++)
		if (lens[i] > (8u << 20))
			return -EFBIG;
	int ret = install_resources(s, part->bundle, count, names, NULL, lens, NULL, 0, part, read, ctx);
	if (ret && part->over)
		compute_states(s);
	return finish(s, ret);
}

/* --- Uninstall -------------------------------------------------------------------------------- */

/* Whether a read-only span holds a copy of record I's module, which would come back. */
static bool readonly_copy(const struct appstore *s, unsigned i) {
	for (unsigned j = 0; j < s->n; j++)
		if (readonly_at(s, s->rec[j].addr) && s->rec[j].name[0] &&
		        s->rec[j].kind != APPSTORE_TOMBSTONE && same_identity(&s->rec[j], &s->rec[i]))
			return true;
	return false;
}

/* Uninstalls record I: its dead word, and a tombstone if a read-only copy would come back. */
static int remove_record(struct appstore *s, unsigned i) {
	if (!readonly_copy(s, i))
		return retire(s, i);
	char name[NAME_FIELD];
	snprintf(name, sizeof(name), "%s", s->rec[i].name);
	uint32_t len = (uint32_t)strlen(name) + 3;
	uint8_t kind = is_resources(&s->rec[i]) ? APPSTORE_RESOURCES : s->rec[i].kind;
	uint32_t addr = allocate(s, APPSTORE_PAGE, NO_END, -1);
	if (!addr)
		return s->error[0] ? -ENOSPC : fail(s, -ENOSPC, "no writable page for %s's tombstone", name);
	uint8_t *buf = malloc(APPSTORE_PAGE);
	if (!buf)
		return fail(s, -ENOMEM, "out of memory");
	memset(buf, 0, APPSTORE_PAGE);
	memcpy(buf + META_OFF, name, len - 2);
	struct hdr h = {.seq = s->next_seq++, .size = APPSTORE_PAGE, .used = META_OFF + len,
	        .kind = APPSTORE_TOMBSTONE, .core_id = s->e.core_id, .entry_off = ERASED,
	        .strings_off = META_OFF, .strings_len = len};
	h.manifest_off = h.code_off = h.hot_off = h.data_off = h.relocs_off = h.imports_off =
	        h.exports_off = h.providers_off = h.res_off = META_OFF + len;
	memcpy(h.magic, MAGIC, 8);
	h.buried = kind;
	int ret = write_record(s, addr, buf, &h);
	free(buf);
	if (ret)
		return ret;
	int t = add_record(s, addr);
	if (t < 0)
		return t;
	ret = retire_superseded(s, t);
	if (!s->live[t])
		return ret;
	s->live[t] = 0;
	s->tomb[t] = 1;
	return ret;
}

static bool links_to(const struct appstore_module *m, const char *lib) {
	char provider[NAME_FIELD], min[16];
	if (m->kind == APPSTORE_RESOURCES)
		return false;
	for (unsigned k = 0; requirement(m->manifest, m->manifest_len, k, provider, min); k++)
		if (!strcmp(provider, lib))
			return true;
	return false;
}

/* Whether M links to library LIB or opens it while it runs ("requires", "uses"). */
static bool uses(const struct appstore_module *m, const char *lib) {
	if (links_to(m, lib))
		return true;
	if (m->kind == APPSTORE_RESOURCES)
		return false;
	const char *u;
	for (unsigned k = 0; (u = appstore_manifest(m, "uses", k)) != NULL; k++)
		if (!strcmp(u, lib))
			return true;
	return false;
}

static bool used_by_others(struct appstore *s, const struct appstore_module *lib) {
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && &s->rec[i] != lib && uses(&s->rec[i], lib->name))
			return true;
	return false;
}

/* BUNDLE's files, once nothing else of it is left. */
static int remove_files_left(struct appstore *s, const char *bundle) {
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && s->rec[i].kind != APPSTORE_RESOURCES && !strcmp(s->rec[i].bundle, bundle))
			return 0;
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && s->rec[i].kind == APPSTORE_RESOURCES && !strcmp(s->rec[i].name, bundle))
			return remove_record(s, i);
	return 0;
}

static int uninstall(struct appstore *s, const char *name, char *why, size_t why_len) {
	s->error[0] = 0;
	struct appstore_module *m = live_named(s, name, false);
	if (!m) {
		/* A bundle's resources alone. */
		for (unsigned i = 0; i < s->n; i++)
			if (s->live[i] && s->rec[i].kind == APPSTORE_RESOURCES && !strcmp(s->rec[i].name, name)) {
				int ret = remove_record(s, i);
				return ret ? say(why, why_len, ret, "%s", s->error)
				           : say(why, why_len, 0, "%s uninstalled", name);
			}
		return say(why, why_len, -ENOENT, "%s is not installed", name);
	}
	if (s->e.in_use && s->e.in_use(s->e.ctx, m))
		return say(why, why_len, -EBUSY, "%s is running: close it first", name);
	if (m->kind == APPSTORE_LIBRARY && used_by_others(s, m))
		return say(why, why_len, -EBUSY, "%s is a library other packages use", name);
	char bundle[NAME_FIELD];
	snprintf(bundle, sizeof(bundle), "%s", m->bundle);
	int ret = remove_record(s, (unsigned)(m - s->rec));
	if (ret)
		return say(why, why_len, ret, "%s", s->error);
	/* The bundle's libraries nothing else uses, then its files once nothing of it is left. */
	for (bool again = true; again;) {
		again = false;
		for (unsigned i = 0; i < s->n; i++) {
			struct appstore_module *l = &s->rec[i];
			if (!s->live[i] || l->kind != APPSTORE_LIBRARY || strcmp(l->bundle, bundle) ||
			        used_by_others(s, l) || (s->e.in_use && s->e.in_use(s->e.ctx, l)))
				continue;
			if (!remove_record(s, i))
				again = true;
		}
	}
	remove_files_left(s, bundle);
	compute_states(s);
	return say(why, why_len, 0, "%s uninstalled", name);
}

int appstore_uninstall(struct appstore *s, const char *name, char *why, size_t why_len) {
	return finish(s, uninstall(s, name, why, why_len));
}

static bool of_package(const struct appstore_module *m, const char *bundle) {
	return !strcmp(m->kind == APPSTORE_RESOURCES ? m->name : m->bundle, bundle);
}

static int uninstall_package(
        struct appstore *s, const char *bundle, char *why, size_t why_len) {
	s->error[0] = 0;
	bool found = false, removed = false;
	for (unsigned i = 0; i < s->n; i++) {
		if (!s->live[i] || !of_package(&s->rec[i], bundle))
			continue;
		found = true;
		if (s->e.in_use && s->rec[i].kind != APPSTORE_RESOURCES &&
		        s->e.in_use(s->e.ctx, &s->rec[i]))
			return say(why, why_len, -EBUSY, "%s is running: close it first", s->rec[i].name);
	}
	if (!found)
		return say(why, why_len, -ENOENT, "%s is not installed", bundle);
	/* Its programs and apps, then its libraries no other package uses, then its files once
	 * nothing of it is left. */
	for (unsigned i = 0; i < s->n; i++) {
		struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || !of_package(m, bundle) || m->kind == APPSTORE_RESOURCES ||
		        m->kind == APPSTORE_LIBRARY)
			continue;
		if (remove_record(s, i))
			return say(why, why_len, -EIO, "%s", s->error);
		removed = true;
	}
	for (bool again = true; again;) {
		again = false;
		for (unsigned i = 0; i < s->n; i++) {
			struct appstore_module *m = &s->rec[i];
			if (!s->live[i] || !of_package(m, bundle) || m->kind != APPSTORE_LIBRARY ||
			        used_by_others(s, m))
				continue;
			if (remove_record(s, i))
				return say(why, why_len, -EIO, "%s", s->error);
			again = removed = true;
		}
	}
	const char *kept = NULL;
	for (unsigned i = 0; i < s->n && !kept; i++)
		if (s->live[i] && of_package(&s->rec[i], bundle) && s->rec[i].kind != APPSTORE_RESOURCES)
			kept = s->rec[i].name;
	for (unsigned i = 0; !kept && i < s->n; i++)
		if (s->live[i] && of_package(&s->rec[i], bundle) && remove_record(s, i))
			return say(why, why_len, -EIO, "%s", s->error);
	compute_states(s);
	if (kept && !removed)
		return say(why, why_len, -EBUSY, "%s is a library other packages use", bundle);
	if (kept)
		return say(why, why_len, 0, "%s uninstalled, but %s stays: another package uses it", bundle,
		        kept);
	return say(why, why_len, 0, "%s uninstalled", bundle);
}

int appstore_uninstall_package(struct appstore *s, const char *bundle, char *why, size_t why_len) {
	return finish(s, uninstall_package(s, bundle, why, why_len));
}

/* Marks in SET what an uninstall of WHAT would leave without a library: the packages, whole, whose
 * modules use library WHAT, or a library of package WHAT when it is only libraries; then theirs. */
static void mark_users(const struct appstore *s, const char *what, bool package,
        uint8_t set[APPSTORE_MAX]) {
	uint8_t seed[APPSTORE_MAX] = {0};
	memset(set, 0, APPSTORE_MAX);
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || m->kind == APPSTORE_RESOURCES ||
		        strcmp(package ? m->bundle : m->name, what))
			continue;
		if (m->kind != APPSTORE_LIBRARY)
			return;
		seed[i] = 1;
	}
	for (bool again = true; again;) {
		again = false;
		for (unsigned l = 0; l < s->n; l++) {
			if ((!seed[l] && !set[l]) || s->rec[l].kind != APPSTORE_LIBRARY)
				continue;
			for (unsigned i = 0; i < s->n; i++) {
				if (!s->live[i] || set[i] || (package && seed[i]) || !uses(&s->rec[i], s->rec[l].name))
					continue;
				for (unsigned k = 0; k < s->n; k++)
					if (s->live[k] && s->rec[k].kind != APPSTORE_RESOURCES &&
					        !strcmp(s->rec[k].bundle, s->rec[i].bundle))
						set[k] = 1;
				again = true;
			}
		}
	}
}

unsigned appstore_users(const struct appstore *s, const char *what, bool package,
        const struct appstore_module **out, unsigned max) {
	uint8_t set[APPSTORE_MAX];
	unsigned n = 0;
	mark_users(s, what, package, set);
	for (unsigned i = 0; i < s->n; i++) {
		if (!set[i] || (!package && !strcmp(s->rec[i].name, what)))
			continue;
		if (n < max)
			out[n] = &s->rec[i];
		n++;
	}
	return n;
}

int appstore_uninstall_users(struct appstore *s, const char *what, bool package, char *why,
        size_t why_len) {
	uint8_t set[APPSTORE_MAX];
	int ret = 0;
	s->error[0] = 0;
	mark_users(s, what, package, set);
	/* By name: a removal may move the others to other slots. */
	char(*name)[NAME_FIELD] = calloc(APPSTORE_MAX, sizeof(*name));
	unsigned n = 0;
	if (!name)
		return say(why, why_len, -ENOMEM, "out of memory");
	/* Programs and apps first: a power cut then leaves no app without its library. */
	for (unsigned pass = 0; pass < 2; pass++)
		for (unsigned i = 0; !ret && i < s->n; i++) {
			if (!set[i] || (s->rec[i].kind == APPSTORE_LIBRARY) != (pass == 1))
				continue;
			if (s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[i]))
				ret = say(why, why_len, -EBUSY, "%s is running: close it first", s->rec[i].name);
			snprintf(name[n++], sizeof(*name), "%s", s->rec[i].name);
		}
	for (unsigned k = 0; !ret && k < n; k++) {
		struct appstore_module *m = live_named(s, name[k], false);
		char bundle[NAME_FIELD];
		if (!m)
			continue;
		snprintf(bundle, sizeof(bundle), "%s", m->bundle);
		ret = remove_record(s, (unsigned)(m - s->rec));
		if (!ret)
			ret = remove_files_left(s, bundle);
		if (ret)
			say(why, why_len, ret, "%s", s->error);
	}
	free(name);
	compute_states(s);
	if (ret)
		return finish(s, ret);
	if (package ? !appstore_has_package(s, what) : !live_named(s, what, false))
		return finish(s, say(why, why_len, 0, "%s uninstalled", what));
	return package ? appstore_uninstall_package(s, what, why, why_len)
	               : appstore_uninstall(s, what, why, why_len);
}

/* --- Compaction ------------------------------------------------------------------------------- */

int appstore_compact(struct appstore *s) {
	/* Erase every block that holds no live module but isn't erased. */
	struct space sp;
	int ret = space_init(s, &sp, 0, 0);
	if (ret)
		return ret;
	for (unsigned k = 0; !ret && k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		for (uint32_t b = span->start; !ret && b < span->start + span->size; b += span->block) {
			bool dirty = false;
			for (uint32_t p = b; p < b + span->block; p += APPSTORE_PAGE)
				dirty |= sp.status[page_index(&sp, p)] == PAGE_USED;
			if (dirty && block_erasable(s, &sp, b, span->block)) {
				ret = erase(s, b);
				if (ret)
					fail(s, ret, "erase at %08lx failed", (unsigned long)b);
			}
		}
	}
	space_free(&sp);
	if (ret)
		return ret;
	/* Drop the records erased from the table. */
	unsigned w = 0;
	for (unsigned i = 0; i < s->n; i++) {
		const struct hdr *h = hdr_at(s, s->rec[i].addr);
		if (!s->live[i] && !s->tomb[i] && memcmp(h->magic, MAGIC, 8) != 0)
			continue;
		s->rec[w] = s->rec[i];
		s->live[w] = s->live[i];
		s->tomb[w] = s->tomb[i];
		w++;
	}
	s->n = w;
	return 0;
}

/* --- A shorter area ---------------------------------------------------------------------------- */

static bool reaches(const struct appstore *s, unsigned i, uint32_t limit) {
	return (s->live[i] || s->tomb[i]) && s->rec[i].addr + s->rec[i].size > limit;
}

bool appstore_fits_below(const struct appstore *s, uint32_t limit) {
	uint32_t room = 0, need = 0;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		if (!span->readonly && span->start < limit)
			room += (span->start + span->size < limit ? span->start + span->size : limit) - span->start;
	}
	for (unsigned i = 0; i < s->n; i++) {
		if (readonly_at(s, s->rec[i].addr) && reaches(s, i, limit))
			return false;
		if ((s->live[i] || s->tomb[i]) && !readonly_at(s, s->rec[i].addr))
			need += s->rec[i].size;
	}
	/* The packing leaves gaps, and libraries that moved have their users written again. */
	return need <= room - room / 16;
}

/* A tombstone copied below the limit: the old one is retired once the new one is committed. */
static int move_tomb(struct appstore *s, unsigned i, uint32_t limit) {
	uint32_t size = s->rec[i].size, addr = allocate_outside(s, size, NO_END, limit, ~0u);
	uint8_t *buf = addr ? malloc(size) : NULL;
	if (!buf)
		return addr ? fail(s, -ENOMEM, "out of memory") : -ENOSPC;
	struct hdr h = *hdr_of(s, &s->rec[i]);
	memcpy(buf, at(s, s->rec[i].addr), size);
	h.seq = s->next_seq++;
	int ret = write_record(s, addr, buf, &h);
	free(buf);
	int n = ret ? ret : add_record(s, addr);
	if (n < 0)
		return n;
	s->live[n] = 0;
	s->tomb[n] = 1;
	ret = retire(s, i);
	s->tomb[i] = 0;
	return ret;
}

/* Record I below LIMIT: into free pages, or those of a window whose smaller records go elsewhere,
 * past LIMIT too if there is no other room; they have their turn later. */
static int move_below(struct appstore *s, unsigned i, uint32_t limit) {
	for (int attempt = 0; attempt < 8; attempt++) {
		int ret = s->tomb[i] ? move_tomb(s, i, limit) : move_record(s, i, limit, ~0u);
		if (ret != -ENOSPC)
			return ret;
		struct space sp;
		if (space_init(s, &sp, 0, 0))
			return -ENOMEM;
		uint32_t size = s->rec[i].size, end = 0;
		s->limit = limit;
		uint32_t from = movable_window(s, &sp, size, record_end(s, &s->rec[i]), (int)i, size, &end);
		s->limit = 0;
		space_free(&sp);
		if (!from)
			break;
		for (unsigned j = 0; j < s->n; j++)
			if (s->live[j] && s->rec[j].addr < end && s->rec[j].addr + s->rec[j].size > from &&
			        (ret = move_record(s, j, from, end)) != 0)
				return ret;
	}
	return fail(s, -ENOSPC, "no room for %s", s->rec[i].name);
}

int appstore_evacuate(struct appstore *s, uint32_t limit) {
	int ret = 0;
	s->error[0] = 0;
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && s->e.in_use && s->e.in_use(s->e.ctx, &s->rec[i]))
			return fail(s, -EBUSY, "%s is running", s->rec[i].name);
	if (s->unfinished)
		ret = finish_changes(s);
	/* The largest first: a record that makes way is always smaller than the one it makes way for,
	 * so none comes back once it lies below. */
	while (!ret) {
		int next = -1;
		for (unsigned i = 0; i < s->n; i++)
			if (reaches(s, i, limit) && (next < 0 || s->rec[i].size > s->rec[next].size))
				next = (int)i;
		if (next < 0)
			break;
		ret = move_below(s, (unsigned)next, limit);
	}
	/* The users of what moved are linked again, below LIMIT too. */
	s->limit = ret ? 0 : limit;
	ret = finish(s, ret);
	s->limit = 0;
	return ret;
}

/* --- Queries ---------------------------------------------------------------------------------- */

unsigned appstore_count(const struct appstore *s) {
	unsigned n = 0;
	for (unsigned i = 0; i < s->n; i++)
		n += s->live[i];
	return n;
}

/* The live modules by installed_before(). Kept, as a list asks for every index, and worked out
 * again when the records it was made from differ: then no change of them has to say so. */
static void sort_order(const struct appstore *s, struct appstore_order *o) {
	uint32_t sum = 2166136261u;
	for (unsigned i = 0; i < s->n; i++) {
		const uint32_t v[] = {s->live[i], s->rec[i].seq, s->rec[i].addr};
		for (unsigned k = 0; k < 3; k++)
			sum = (sum ^ v[k]) * 16777619u;
	}
	if (o->records == s->n && o->sum == sum)
		return;
	o->n = 0;
	for (unsigned i = 0; i < s->n; i++) {
		if (!s->live[i])
			continue;
		unsigned at = o->n++;
		for (; at && installed_before(&s->rec[i], &s->rec[o->at[at - 1]]); at--)
			o->at[at] = o->at[at - 1];
		o->at[at] = (uint8_t)i;
	}
	o->records = s->n;
	o->sum = sum;
}

const struct appstore_module *appstore_at(const struct appstore *s, unsigned index) {
	struct appstore_order *o = (struct appstore_order *)&s->order;
	sort_order(s, o);
	return index < o->n ? &s->rec[o->at[index]] : NULL;
}

unsigned appstore_running(
        const struct appstore *s, const struct appstore_module **out, unsigned max) {
	unsigned n = 0;
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (s->live[i] && m->opened > 0 &&
		        (m->kind == APPSTORE_CONSOLE || m->kind == APPSTORE_UI)) {
			if (n < max)
				out[n] = m;
			n++;
		}
	}
	return n;
}

bool appstore_has_package(const struct appstore *s, const char *bundle) {
	for (unsigned i = 0; i < s->n; i++)
		if (s->live[i] && !strcmp(s->rec[i].bundle, bundle))
			return true;
	return false;
}

bool appstore_replaceable(
        const struct appstore *s, const struct appstore_module *m, const char *sdk) {
	bool module = false;
	if (m->managed)
		return true;
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *o = &s->rec[i];
		if (!s->live[i] || o->kind == APPSTORE_RESOURCES || strcmp(o->bundle, m->bundle))
			continue;
		module = true;
		if (!o->managed && (sdk_accepts(s->e.core_version, o) || sdk_accepts(sdk, o)))
			return false;
	}
	return module;
}

const struct appstore_module *appstore_find(const struct appstore *s, const char *name) {
	return live_named((struct appstore *)s, name, false);
}

int appstore_export(const struct appstore *s, const struct appstore_module *m, const char *name,
        uint32_t *addr) {
	const struct hdr *h = hdr_of(s, m);
	const struct sexport *ex = (const struct sexport *)(const void *)at(s, m->addr + h->exports_off);
	for (uint32_t k = 0; k < h->nexports; k++) {
		if (ex[k].name_off >= h->used)
			continue;
		const char *n = (const char *)at(s, m->addr + ex[k].name_off);
		if (strncmp(n, name, h->used - ex[k].name_off) != 0)
			continue;
		uint32_t base = ex[k].region == ELFLOAD_CODE  ? m->code
		              : ex[k].region == ELFLOAD_HOT ? m->hot_va
		              : ex[k].region == ELFLOAD_DATA ? m->data_va
		                                               : 0;
		if (!base)
			return -ENOENT;
		*addr = base + ex[k].off;
		return 0;
	}
	return -ENOENT;
}

const char *appstore_resource_at(const struct appstore *s, const struct appstore_module *m,
        unsigned i, const uint8_t **bytes, uint32_t *len) {
	if (i >= m->res_count)
		return NULL;
	const struct hdr *h = hdr_of(s, m);
	const struct sres *dir = (const struct sres *)(const void *)at(s, m->res);
	if (dir[i].name_off >= h->used || dir[i].off > h->used || dir[i].len > h->used - dir[i].off)
		return NULL;
	*bytes = at(s, m->addr + dir[i].off);
	*len = dir[i].len;
	return (const char *)at(s, m->addr + dir[i].name_off);
}

const uint8_t *appstore_resource(const struct appstore *s, const char *bundle, const char *name,
        uint32_t *len) {
	for (unsigned i = 0; i < s->n; i++) {
		const struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || m->kind != APPSTORE_RESOURCES || strcmp(m->name, bundle))
			continue;
		for (unsigned k = 0; k < m->res_count; k++) {
			const uint8_t *bytes;
			const char *n = appstore_resource_at(s, m, k, &bytes, len);
			if (n && !strcmp(n, name))
				return bytes;
		}
	}
	return NULL;
}

/* --- Running ---------------------------------------------------------------------------------- */

/* The library M was linked to as PROVIDER: another store may have got one of that name since. */
static struct appstore_module *linked_provider(struct appstore *s, const struct appstore_module *m,
        const char *provider, struct appstore **in) {
	const struct sprovider *pv;
	unsigned np = providers_of(s, m, &pv);
	if (!strcmp(provider, "core"))
		return NULL;
	for (unsigned k = 0; k < np; k++) {
		if (strncmp(pv[k].name, provider, NAME_FIELD))
			continue;
		for (*in = s; *in; *in = (*in)->e.outer) {
			struct appstore_module *p = live_named(*in, provider, true);
			if (p && p->seq == pv[k].seq)
				return p;
		}
	}
	return provider_named(s, provider, in);
}

static int open_one(struct appstore *s, struct appstore_module *m, unsigned depth) {
	if (depth > APPSTORE_MAX)
		return fail(s, -ELOOP, "a dependency loop");
	if (m->state != APPSTORE_READY)
		return fail(s, -ENOEXEC, "%s is %s", m->name, appstore_state_name(m->state));
	if (m->opened++)
		return 0;
	int ret = 0;
	char provider[NAME_FIELD], min[16];
	unsigned opened = 0;
	for (unsigned i = 0; !ret && requirement(m->manifest, m->manifest_len, i, provider, min); i++) {
		if (!strcmp(provider, "core"))
			continue;
		struct appstore *in;
		struct appstore_module *p = linked_provider(s, m, provider, &in);
		ret = p ? open_one(in, p, depth + 1) : fail(s, -ENOENT, "%s is missing", provider);
		if (!ret)
			opened = i + 1;
	}
	if (!ret && m->data_size && s->e.map_data)
		ret = s->e.map_data(s->e.ctx, m->data_va, up(m->data_size, APPSTORE_PAGE), at(s, m->data),
		        m->data_init);
	if (!ret && m->hot_size && s->e.map_hot && !in_memory(s)) {
		ret = s->e.map_hot(s->e.ctx, m->hot_va, m->hot, up(m->hot_size, APPSTORE_PAGE));
		if (ret && m->data_size && s->e.unmap)
			s->e.unmap(s->e.ctx, m->data_va, up(m->data_size, APPSTORE_PAGE));
	}
	if (ret) {
		m->opened--;
		for (unsigned i = 0; i < opened && requirement(m->manifest, m->manifest_len, i, provider, min); i++) {
			struct appstore *in;
			struct appstore_module *p = linked_provider(s, m, provider, &in);
			if (p)
				appstore_close(in, p);
		}
		if (!s->error[0])
			fail(s, ret, "%s: out of memory", m->name);
	}
	return ret;
}

int appstore_open(struct appstore *s, const struct appstore_module *m) {
	s->error[0] = 0;
	return open_one(s, (struct appstore_module *)m, 0);
}

/* Takes one opening of M back; FN for each module that is then no longer open. */
static void let_go(struct appstore *s, struct appstore_module *m, appstore_fn *fn, void *ctx) {
	if (m->opened <= 0 || --m->opened)
		return;
	fn(ctx, s, m);
	char provider[NAME_FIELD], min[16];
	for (unsigned i = 0; requirement(m->manifest, m->manifest_len, i, provider, min); i++) {
		struct appstore *in;
		struct appstore_module *p = linked_provider(s, m, provider, &in);
		if (p)
			let_go(in, p, fn, ctx);
	}
}

/* let_go's counts back as they were. */
static void take_back(struct appstore *s, struct appstore_module *m) {
	if (m->opened++)
		return;
	char provider[NAME_FIELD], min[16];
	for (unsigned i = 0; requirement(m->manifest, m->manifest_len, i, provider, min); i++) {
		struct appstore *in;
		struct appstore_module *p = linked_provider(s, m, provider, &in);
		if (p)
			take_back(in, p);
	}
}

static void unmap_one(void *ctx, struct appstore *s, const struct appstore_module *m) {
	(void)ctx;
	if (m->hot_size && s->e.unmap && !in_memory(s))
		s->e.unmap(s->e.ctx, m->hot_va, up(m->hot_size, APPSTORE_PAGE));
	if (m->data_size && s->e.unmap)
		s->e.unmap(s->e.ctx, m->data_va, up(m->data_size, APPSTORE_PAGE));
}

void appstore_close(struct appstore *s, const struct appstore_module *m) {
	let_go(s, (struct appstore_module *)m, unmap_one, NULL);
}

void appstore_held(
        struct appstore *s, const struct appstore_module *m, appstore_fn *fn, void *ctx) {
	if (m->opened <= 0)
		return;
	let_go(s, (struct appstore_module *)m, fn, ctx);
	take_back(s, (struct appstore_module *)m);
}

static void reset_one(void *ctx, struct appstore *s, const struct appstore_module *m) {
	(void)ctx;
	if (m->data_size && s->e.reset_data)
		s->e.reset_data(s->e.ctx, m->data_va, up(m->data_size, APPSTORE_PAGE), at(s, m->data),
		        m->data_init);
}

void appstore_reset(struct appstore *s, const struct appstore_module *m) {
	appstore_held(s, m, reset_one, NULL);
}

int release_remove(struct appstore *s, unsigned i) {
	if (i >= s->n || !s->live[i] || readonly_copy(s, i) ||
	        !appstore_replaceable(s, &s->rec[i], s->e.core_version))
		return -EPERM;
	int ret = retire(s, i);
	compute_states(s);
	return ret;
}

/* Use the allocator's page map without programming flash. */
static void simulate_take(struct appstore *s, struct space *sp, uint32_t a, uint32_t size) {
	const struct appstore_span *span = &s->f.span[span_of(s, a)];
	for (uint32_t p = a; p < a + size; p += APPSTORE_PAGE) {
		if (sp->status[page_index(sp, p)] != PAGE_USED)
			continue;
		uint32_t b = p - (p - span->start) % span->block;
		memset(sp->status + page_index(sp, b), PAGE_FREE, span->block / APPSTORE_PAGE);
	}
	memset(sp->status + page_index(sp, a), PAGE_LIVE, size / APPSTORE_PAGE);
}

/* A large replacement can share its first or last erase block with a
 * smaller record. Use allocate()'s own window selection and find_run()
 * outside that window. Only compact after reclaim, when removal indices
 * are no longer needed. Leave pinned records and linked providers alone. */
static bool simulate_compact(struct appstore *s, struct space *sp, uint32_t size, uint32_t to) {
	uint32_t end = 0;
	uint32_t start = movable_window(s, sp, size, to, -1, ~0u, &end);
	if (!start)
		return false;
	for (unsigned i = 0; i < s->n; i++) {
		struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || m->addr >= end || m->addr + m->size <= start)
			continue;
		if (m->state != APPSTORE_READY || !m->seq)
			return false;
		if (m->kind == APPSTORE_LIBRARY)
			for (unsigned j = 0; j < s->n; j++)
				if (s->live[j] && (!s->rec[j].seq || links_to(&s->rec[j], m->name)))
					return false;
		memset(sp->status + page_index(sp, start), PAGE_RESERVED, (end - start) / APPSTORE_PAGE);
		uint32_t a = find_run(s, sp, m->size, record_end(s, m), NULL);
		if (!a)
			return false;
		simulate_take(s, sp, a, m->size);
		memset(sp->status + page_index(sp, m->addr), PAGE_USED, m->size / APPSTORE_PAGE);
		m->addr = a;
	}
	memset(sp->status + page_index(sp, start), PAGE_USED, (end - start) / APPSTORE_PAGE);
	return true;
}

static int simulate_place(
        struct appstore *s, struct space *sp, struct appstore_module m, int old, bool compact) {
	unsigned slot = record_slot(s);
	if (slot >= APPSTORE_MAX)
		return -ENOSPC;
	m.hot_va = window_slot(s, true, up(m.hot_size, APPSTORE_PAGE), old);
	m.data_va = window_slot(s, false, up(m.data_size, APPSTORE_PAGE), old);
	if ((m.hot_size && !m.hot_va) || (m.data_size && !m.data_va))
		return -ENOSPC;
	uint32_t a = find_run(s, sp, m.size, record_end(s, &m), NULL);
	if (!a && compact && simulate_compact(s, sp, m.size, record_end(s, &m)))
		a = find_run(s, sp, m.size, record_end(s, &m), NULL);
	if (!a)
		return -ENOSPC;
	simulate_take(s, sp, a, m.size);
	m.addr = a;
	s->rec[slot] = m;
	s->tomb[slot] = m.kind == APPSTORE_TOMBSTONE;
	s->live[slot] = !s->tomb[slot];
	if (slot == s->n)
		s->n++;
	return 0;
}

/* Try keeping this record's address. Account for every block even when
 * the payload may turn out to need no writes there. Only move independent
 * neighbours, never a pending removal or a previously simulated record.
 * A failed placement retries the plan with ordinary allocations. */
static int simulate_replace(struct appstore *s, struct space *sp, struct release *r,
        const struct appstore *original, struct release_item *item) {
	unsigned old = (unsigned)item->old;
	struct appstore_module *m = &s->rec[old];
	struct appstore_part *p = &item->part;
	const struct appstore_span *span = &s->f.span[span_of(s, m->addr)];
	if (!m->managed || m->addr + p->size > span->start + span->size)
		return 0;
	uint32_t block = span->block, first = m->addr / block * block;
	uint32_t end = replacement_end(m->addr, p->size, block);
	uint32_t moves = 0;
	for (unsigned i = 0; neighbour(s, old, first, end, &i); i++) {
		const struct appstore_module *n = &s->rec[i];
		if (s->tomb[i] || r->remove[i] || !n->seq || n->state != APPSTORE_READY ||
		        (n->kind == APPSTORE_LIBRARY && provides(original, n)) ||
		        record_slot(s) >= APPSTORE_MAX)
			return 0;
		moves += n->size;
	}
	/* A small standalone allocation is cheaper than moving a larger neighbour. */
	if (moves >= p->size)
		return 0;
	uint32_t hot = window_slot(s, true, up(p->hot, APPSTORE_PAGE), item->old);
	uint32_t data = window_slot(s, false, up(p->data, APPSTORE_PAGE), item->old);
	if ((p->hot && !hot) || (p->data && !data) || m->addr + p->size > reach_end(s, hot, p->hot))
		return 0;
	memset(sp->status + page_index(sp, first), PAGE_RESERVED, (end - first) / APPSTORE_PAGE);
	for (unsigned i = 0; neighbour(s, old, first, end, &i); i++) {
		struct appstore_module *n = &s->rec[i];
		uint32_t a = find_run(s, sp, n->size, record_end(s, n), NULL);
		if (!a)
			return -ENOSPC;
		simulate_take(s, sp, a, n->size);
		memset(sp->status + page_index(sp, n->addr), PAGE_USED, n->size / APPSTORE_PAGE);
		memset(sp->status + page_index(sp, first), PAGE_RESERVED, (end - first) / APPSTORE_PAGE);
		n->addr = a;
		n->seq = 0;
	}
	memset(sp->status + page_index(sp, first), PAGE_USED, (end - first) / APPSTORE_PAGE);
	memset(sp->status + page_index(sp, m->addr), PAGE_USED, m->size / APPSTORE_PAGE);
	memset(sp->status + page_index(sp, m->addr), PAGE_LIVE, p->size / APPSTORE_PAGE);
	m->hot_va = hot;
	m->data_va = data;
	m->hot_size = p->hot;
	m->data_size = p->data;
	m->size = p->size;
	m->seq = 0;
	p->replace_at = m->addr;
	if (block + 4 > r->block_workspace)
		r->block_workspace = block + 4;
	return 0;
}

/* An app that doesn't run today can't keep others from their update. */
static int simulate(struct appstore *s, struct space *sp, struct release *r,
        const struct appstore_env *target, const struct appstore *original) {
	int ret;
	unsigned n = s->n;
	bool relink[APPSTORE_MAX] = {0}, after[APPSTORE_MAX] = {0};
	if (r->firmware)
		s->e = *target;
	/* The Store job closes running modules before writing. */
	s->e.in_use = NULL;
	for (unsigned i = 0; i < n; i++) {
		struct appstore_module *m = &s->rec[i];
		if (!s->live[i] || m->kind >= APPSTORE_RESOURCES)
			continue;
		const bool dead = m->state == APPSTORE_REBUILD;
		if (r->firmware) {
			struct build b = relink_build(s, m);
			char provider[NAME_FIELD], min[16];
			bool bad = !sdk_accepts(r->sdk, m) || import_addresses(s, m, &b, NULL);
			for (unsigned j = 0; requirement(m->manifest, m->manifest_len, j, provider, min); j++)
				if (!strcmp(provider, "core") && elfload_version_cmp(r->sdk, min) < 0)
					bad = true;
			if (bad && !r->remove[i] && !dead) {
				const char *title = appstore_title(m->manifest, m->manifest_len);
				snprintf(r->blocked, sizeof(r->blocked), "%s", title ? title : m->name);
				return -EPROTO;
			}
			relink[i] = !r->remove[i] && !bad && core_moved(s, m);
		}
		if (r->remove[i])
			continue;
		for (unsigned j = 0; j < n; j++) {
			const char *name = s->rec[j].name;
			if (!r->remove[j] || s->rec[j].kind != APPSTORE_LIBRARY || !uses(m, name))
				continue;
			/* Runtime users open a new copy by name. Relink an unchanged
			 * consumer only if the publisher linked this exact input against
			 * the new library. A local build may depend on removed exports. */
			bool replaced = false;
			for (unsigned k = 0; k < r->count; k++)
				if (r->items[k].install && r->items[k].old == (int)j &&
				        r->items[k].part.kind == APPSTORE_LIBRARY)
					replaced = true;
			if (dead) { /* it may get back what it misses, but never another SDK */
				after[i] |= !relink[i] && links_to(m, name) && sdk_accepts(s->e.core_version, m);
				continue;
			}
			if (!replaced)
				return -EBUSY;
			if (links_to(m, name)) {
				bool known = false;
				for (unsigned k = 0; k < r->count; k++)
					if (m->managed && !strcmp(r->items[k].part.name, m->name) &&
					        !memcmp(m->receipt, r->items[k].part.receipt, sizeof(m->receipt)))
						known = true;
				if (!known || relink[i])
					return -EBUSY;
				after[i] = true;
			}
		}
	}
	/* Propagate relinks through library chains in each phase. */
	for (unsigned phase = 0; phase < 2; phase++) {
		bool *moves = phase ? after : relink;
		for (unsigned k = 0; k < n; k++) {
			bool changed = false;
			for (unsigned j = 0; j < n; j++)
				if (moves[j] && s->rec[j].kind == APPSTORE_LIBRARY)
					for (unsigned i = 0; i < n; i++)
						if (s->live[i] && !moves[i] && !r->remove[i] &&
						        s->rec[i].kind < APPSTORE_RESOURCES &&
						        sdk_accepts(s->e.core_version, &s->rec[i]) &&
						        links_to(&s->rec[i], s->rec[j].name))
							moves[i] = changed = true;
			if (!changed)
				break;
		}
	}
	for (unsigned i = 0; i < n; i++)
		if (relink[i]) {
			ret = simulate_place(s, sp, s->rec[i], (int)i, false);
			if (ret)
				return ret;
		}
	/* Under pressure, reclaim obsolete and smaller records first. Keep
	 * multi-block replacements at their addresses if the plan still fits. */
	bool keep[APPSTORE_MAX] = {0};
	if (original && r->reclaim)
		for (unsigned i = 0; i < r->count; i++) {
			int old = r->items[i].old;
			if (!r->items[i].install || old < 0)
				continue;
			uint32_t addr = s->rec[old].addr;
			keep[old] = r->items[i].part.size > s->f.span[span_of(s, addr)].block;
		}
	for (unsigned i = 0; i < n; i++)
		if (r->remove[i]) {
			if (!s->live[i] || readonly_copy(s, i) || readonly_at(s, s->rec[i].addr) || relink[i])
				return -EROFS;
			if (r->reclaim && !keep[i])
				simulate_drop(s, sp, i);
		}
	for (unsigned i = 0; i < r->count; i++)
		if (r->items[i].install) {
			struct appstore_part *p = &r->items[i].part;
			int old = r->items[i].old;
			if (old >= 0 && r->reclaim && !keep[old])
				old = -1;
			if (original && old >= 0) {
				ret = simulate_replace(s, sp, r, original, &r->items[i]);
				if (ret)
					return ret;
				if (p->replace_at)
					continue;
			}
			ret = simulate_place(s, sp,
			        (struct appstore_module){.size = p->size,
			                .hot_size = p->hot,
			                .data_size = p->data,
			                .kind = (uint8_t)p->kind,
			                .name = p->name,
			                .bundle = p->bundle},
			        old, r->reclaim && !original);
			if (!ret && old >= 0)
				simulate_drop(s, sp, (unsigned)old);
			if (ret)
				return ret;
		}
	for (unsigned i = 0; i < n; i++)
		if (after[i]) {
			if (relink[i])
				return -EBUSY;
			ret = simulate_place(s, sp, s->rec[i], (int)i, false);
			if (ret)
				return ret;
		}
	for (unsigned i = 0; i < n; i++)
		if (keep[i])
			r->remove[i] = false;
	return 0;
}

int release_space(struct appstore *s, struct release *r, const struct appstore_env *target) {
	struct appstore *copy = malloc(sizeof(*copy));
	if (!copy)
		return -ENOMEM;
	/* Try in place, then separate copies. Only reclaim early if neither fits. */
	static const struct {
		bool reuse, reclaim;
	} plans[] = {{true, false}, {false, false}, {true, true}, {false, true}};
	int ret = -ENOSPC;
	for (unsigned i = 0; i < sizeof(plans) / sizeof(plans[0]) && ret == -ENOSPC; i++) {
		r->reclaim = plans[i].reclaim;
		r->block_workspace = 0;
		for (unsigned j = 0; j < r->count; j++)
			r->items[j].part.replace_at = 0;
		*copy = *s;
		struct space sp;
		ret = space_init(copy, &sp, 0, 0);
		if (!ret) {
			ret = simulate(copy, &sp, r, target, plans[i].reuse ? s : NULL);
			space_free(&sp);
		}
		if (!r->changes && !r->removals)
			break;
	}
	free(copy);
	return ret;
}
