/* SPDX-License-Identifier: MIT */
#include <upd89/upd89.h>

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define EOCD_SIG     0x06054B50u
#define CENTRAL_SIG  0x02014B50u
#define LOCAL_SIG    0x04034B50u
#define EOCD_BYTES   22u
#define CENTRAL_BYTES 46u
#define LOCAL_BYTES  30u
#define DIRECTORY_MAX 65536u
#define FLAG_ENCRYPTED 1u

/* The image header (tools/fw89img/README.md). */
#define HEADER_CJKT  0x3Cu
#define HEADER_MAGIC 0x40u
#define HEADER_ID    0x54u
#define HEADER_SIZE  0x5Cu
#define ID_BYTES     8u

static uint32_t le16(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t le32(const uint8_t *p) {
	return le16(p) | le16(p + 2) << 16;
}

uint32_t upd89_crc32(uint32_t crc, const void *data, size_t len) {
	static const uint32_t nibble[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190,
	        0x6B6B51F4, 0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
	        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
	const uint8_t *p = data;
	crc = ~crc;
	while (len--) {
		crc ^= *p++;
		crc = crc >> 4 ^ nibble[crc & 15];
		crc = crc >> 4 ^ nibble[crc & 15];
	}
	return ~crc;
}

/* --- The zip -------------------------------------------------------------------------------- */

struct zip {
	const struct upd89_source *src;
	uint8_t *dir;
	uint32_t dir_len, entries;
};

struct entry {
	uint32_t size, packed, crc, local, method, flags;
};

static int read_at(const struct upd89_source *s, uint32_t off, void *buf, uint32_t len) {
	if (off > s->size || len > s->size - off)
		return UPD89_ERR_FORMAT;
	return s->read(s->ctx, off, buf, len) ? UPD89_ERR_READ : 0;
}

static int zip_open(struct zip *z, const struct upd89_source *src) {
	uint8_t tail[EOCD_BYTES + 256];
	uint32_t n = src->size < sizeof(tail) ? src->size : sizeof(tail);
	memset(z, 0, sizeof(*z));
	z->src = src;
	if (n < EOCD_BYTES)
		return UPD89_ERR_FORMAT;
	int r = read_at(src, src->size - n, tail, n);
	if (r)
		return r;
	for (uint32_t i = n - EOCD_BYTES + 1; i-- > 0;) {
		const uint8_t *e = tail + i;
		if (le32(e) != EOCD_SIG || le16(e + 20) != n - i - EOCD_BYTES)
			continue;
		uint32_t start = le32(e + 16);
		z->entries = le16(e + 10);
		z->dir_len = le32(e + 12);
		if (le16(e + 4) || le16(e + 6) || le16(e + 8) != z->entries || !z->dir_len ||
		        z->dir_len > DIRECTORY_MAX || start > src->size || z->dir_len > src->size - start)
			return UPD89_ERR_FORMAT;
		z->dir = malloc(z->dir_len);
		return z->dir ? read_at(src, start, z->dir, z->dir_len) : UPD89_ERR_MEMORY;
	}
	return UPD89_ERR_FORMAT;
}

/* 1 when the zip has NAME, once; 0 when not. */
static int zip_find(const struct zip *z, const char *name, struct entry *out) {
	size_t want = strlen(name);
	int found = 0;
	uint32_t at = 0;
	for (uint32_t i = 0; i < z->entries; i++) {
		const uint8_t *c = z->dir + at;
		if (z->dir_len - at < CENTRAL_BYTES || le32(c) != CENTRAL_SIG)
			return UPD89_ERR_FORMAT;
		uint32_t nlen = le16(c + 28), all = CENTRAL_BYTES + nlen + le16(c + 30) + le16(c + 32);
		if (all > z->dir_len - at)
			return UPD89_ERR_FORMAT;
		at += all;
		if (nlen != want || memcmp(c + CENTRAL_BYTES, name, nlen))
			continue;
		if (found++)
			return UPD89_ERR_FORMAT;
		*out = (struct entry){.flags = le16(c + 8),
		        .method = le16(c + 10),
		        .crc = le32(c + 16),
		        .packed = le32(c + 20),
		        .size = le32(c + 24),
		        .local = le32(c + 42)};
	}
	return found;
}

/* Where the entry's bytes start; they lie in the file. */
static int entry_data(const struct zip *z, const struct entry *e, uint32_t *data) {
	uint8_t h[LOCAL_BYTES];
	int r = read_at(z->src, e->local, h, sizeof(h));
	if (r)
		return r;
	uint32_t at = e->local + LOCAL_BYTES + le16(h + 26) + le16(h + 28);
	if (le32(h) != LOCAL_SIG || (e->flags & FLAG_ENCRYPTED) || (e->method != 0 && e->method != 8) ||
	        (e->method == 0 && e->packed != e->size) || at > z->src->size ||
	        e->packed > z->src->size - at)
		return UPD89_ERR_FORMAT;
	*data = at;
	return 0;
}

static int read_manifest(const struct zip *z, char **text) {
	struct entry e;
	uint32_t data;
	int r = zip_find(z, UPD89_MANIFEST, &e);
	if (r <= 0)
		return r ? r : UPD89_ERR_MANIFEST;
	if (!e.size || e.size > UPD89_MANIFEST_MAX || e.packed > UPD89_MANIFEST_MAX)
		return UPD89_ERR_MANIFEST;
	if ((r = entry_data(z, &e, &data)) != 0)
		return r;
	char *out = malloc(e.size + 1);
	uint8_t *in = malloc(e.packed + 1);
	if (!out || !in)
		r = UPD89_ERR_MEMORY;
	else if ((r = read_at(z->src, data, e.method ? in : (uint8_t *)out, e.packed)) == 0) {
		if (e.method && z->src->inflate(out, e.size, in, e.packed) != (long)e.size)
			r = UPD89_ERR_DAMAGED;
		else if (upd89_crc32(0, out, e.size) != e.crc)
			r = UPD89_ERR_DAMAGED;
		else if (memchr(out, 0, e.size))
			r = UPD89_ERR_MANIFEST;
	}
	free(in);
	if (r) {
		free(out);
		return r;
	}
	out[e.size] = '\0';
	*text = out;
	return 0;
}

/* --- The manifest --------------------------------------------------------------------------- */

static char *trim(char *s) {
	while (*s == ' ' || *s == '\t')
		s++;
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
		s[--n] = '\0';
	return s;
}

/* TEXT after what OUT holds, with SEP between; whole or not at all. */
static bool append(char *out, size_t size, const char *sep, const char *text) {
	size_t have = strlen(out), gap = have ? strlen(sep) : 0, n = strlen(text);
	if (have + gap + n >= size)
		return false;
	memcpy(out + have, sep, gap);
	memcpy(out + have + gap, text, n + 1);
	return true;
}

/* "File: OFFSET NAME", OFFSET from the flash's start (C notation). */
static int add_file(struct upd89 *u, const struct zip *z, char *value) {
	char *end;
	unsigned long offset = strtoul(value, &end, 0);
	struct entry e;
	if (end == value || (*end != ' ' && *end != '\t') || value[0] == '-' ||
	        offset > UINT32_MAX - UPD89_FLASH_BASE)
		return UPD89_ERR_MANIFEST;
	const char *name = trim(end);
	if (!*name || strlen(name) >= sizeof(u->file[0].name) || u->nfiles == UPD89_FILES)
		return UPD89_ERR_MANIFEST;
	int r = zip_find(z, name, &e);
	if (r <= 0)
		return r ? r : UPD89_ERR_MISSING;
	struct upd89_file f = {.addr = UPD89_FLASH_BASE + (uint32_t)offset,
	        .size = e.size,
	        .packed = e.packed,
	        .crc = e.crc,
	        .deflated = e.method != 0};
	if ((r = entry_data(z, &e, &f.data)) != 0)
		return r;
	strcpy(f.name, name);
	if (f.size > UINT32_MAX - u->total)
		return UPD89_ERR_RANGE;
	u->total += f.size;
	unsigned at = u->nfiles++;
	for (; at && u->file[at - 1].addr > f.addr; at--)
		u->file[at] = u->file[at - 1];
	u->file[at] = f;
	return 0;
}

static int parse(struct upd89 *u, const struct zip *z, char *text) {
	if (!strncmp(text, "\xEF\xBB\xBF", 3))
		text += 3;
	for (char *line = text, *next; line; line = next) {
		if ((next = strchr(line, '\n')) != NULL)
			*next++ = '\0';
		line = trim(line);
		if (!*line || *line == '#')
			continue;
		char *value = strchr(line, ':');
		if (!value)
			return UPD89_ERR_MANIFEST;
		*value++ = '\0';
		char *key = trim(line);
		value = trim(value);
		bool ok = true;
		if (!strcasecmp(key, "Name"))
			ok = !u->name[0] && append(u->name, sizeof(u->name), "", value);
		else if (!strcasecmp(key, "Version"))
			ok = !u->version[0] && append(u->version, sizeof(u->version), "", value);
		else if (!strcasecmp(key, "Description"))
			ok = append(u->description, sizeof(u->description), "\n", value);
		else if (!strcasecmp(key, "SDK"))
			ok = !u->sdk[0] && append(u->sdk, sizeof(u->sdk), "", value);
		else if (!strcasecmp(key, "Image"))
			ok = append(u->images, sizeof(u->images), " ", value);
		else if (!strcasecmp(key, "Layout"))
			ok = append(u->layouts, sizeof(u->layouts), " ", value);
		else if (!strcasecmp(key, "File")) {
			int r = add_file(u, z, value);
			if (r)
				return r;
		}
		if (!ok)
			return UPD89_ERR_MANIFEST;
	}
	return u->name[0] && u->version[0] && u->nfiles ? 0 : UPD89_ERR_MANIFEST;
}

int upd89_open(struct upd89 *u, const struct upd89_source *src) {
	struct zip z;
	char *text = NULL;
	memset(u, 0, sizeof(*u));
	int r = zip_open(&z, src);
	if (!r)
		r = read_manifest(&z, &text);
	if (!r)
		r = parse(u, &z, text);
	free(text);
	free(z.dir);
	return r;
}

/* --- The checks ----------------------------------------------------------------------------- */

static bool overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
	return a < b ? alen > b - a : blen > a - b;
}

static bool has_word(const char *list, const char *word) {
	size_t n = strlen(word);
	for (const char *p = list; *p;) {
		size_t len = strcspn(p, " ,");
		if (len == n && !strncasecmp(p, word, n))
			return true;
		p += len;
		p += strspn(p, " ,");
	}
	return false;
}

static const struct upd89_file *file_from(const struct upd89 *u, uint32_t addr) {
	for (unsigned i = 0; i < u->nfiles; i++)
		if (u->file[i].addr == addr)
			return &u->file[i];
	return NULL;
}

const struct upd89_file *upd89_firmware(const struct upd89 *u, const struct upd89_phone *p) {
	return file_from(u, p->fw_start);
}

uint32_t upd89_firmware_size(const struct upd89 *u, const struct upd89_phone *p) {
	const struct upd89_file *last = file_from(u, p->gap_end ? p->gap_end : p->fw_start);
	return last ? last->addr + last->size - p->fw_start : 0;
}

static bool in_firmware(const struct upd89_phone *p, uint32_t addr) {
	return addr - p->fw_start < p->fw_size && (addr < p->gap_start || addr >= p->gap_end);
}

static bool firmware_whole(const struct upd89 *u, const struct upd89_phone *p) {
	const struct upd89_file *f = upd89_firmware(u, p);
	return f && (!p->gap_end || (f->addr + f->size == p->gap_start && file_from(u, p->gap_end)));
}

int upd89_check(const struct upd89 *u, const struct upd89_phone *p) {
	if (u->images[0] && !has_word(u->images, p->image) && !has_word(u->images, p->board))
		return UPD89_ERR_PHONE;
	if (p->layout ? !has_word(u->layouts, p->layout) : u->layouts[0] != '\0')
		return UPD89_ERR_PHONE;
	for (unsigned i = 0; i < u->nfiles; i++) {
		const struct upd89_file *f = &u->file[i];
		if (!f->size || (f->addr & 1) || f->addr < p->fw_start || f->addr >= p->end ||
		        f->size > p->end - f->addr)
			return UPD89_ERR_RANGE;
		for (unsigned k = 0; k < p->nkept; k++)
			if (overlaps(f->addr, f->size, p->kept[k][0], p->kept[k][1]))
				return UPD89_ERR_RANGE;
		if (i && overlaps(f->addr, f->size, f[-1].addr, f[-1].size))
			return UPD89_ERR_OVERLAP;
		if (in_firmware(p, f->addr) && !firmware_whole(u, p))
			return UPD89_ERR_IMAGE;
	}
	return 0;
}

int upd89_check_header(const uint8_t *head, uint32_t size, const struct upd89_phone *p) {
	char id[ID_BYTES + 1] = "";
	if (size < UPD89_HEADER_BYTES || memcmp(head + HEADER_CJKT, "CJKT", 4) ||
	        memcmp(head + HEADER_MAGIC, "FW89", 4) || le32(head + HEADER_SIZE) > size ||
	        (p->gap_end && le32(head + HEADER_SIZE) <= p->gap_end - p->fw_start))
		return UPD89_ERR_IMAGE;
	memcpy(id, head + HEADER_ID, ID_BYTES);
	return strcmp(id, p->image) && strcmp(id, p->board) ? UPD89_ERR_PHONE : 0;
}
