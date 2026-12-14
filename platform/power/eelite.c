/* SPDX-License-Identifier: MIT */
/*
 * EELITE and EEFULL block lookup (eelite.h), read only. The partition and index format is the one
 * the bsp's EEPROM parser reads (unit/eeprom.c, MIT, pmb887x-dev, Copyright (c) 2016-2026),
 * written up in doc/hw/battery.md. EEFULL differs in its name, ids from 5000 (stored less 5000,
 * 32 bits in both layouts), 32-bit sizes in the NSG index with blocks up to 0x200 bytes inline,
 * and a version byte before the data instead of after it (6 bytes of metadata when the version
 * has bit 7 set).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "eelite.h"

#define PART_BLOCK     0x10000u
#define SG_SIZE        (PART_BLOCK * 2)
#define NSG_SIZE       (PART_BLOCK * 4)
#define SG_HEADER      16u
#define NSG_HEADER     32u
#define SG_ENTRY       16u
#define NSG_ENTRY      32u
#define CHUNK          16u
#define STATE_MASK     0xAAAAAAAAu
#define STATE_FREE     0xAAAAAAAAu
#define STATE_WRITING  0xAAAAAAA8u
#define STATE_VALID    0xAAAAAA80u
#define STATE_OBSOLETE 0xAAAAAA00u
#define MARKER         0xFFFFFFF0u
#define MAX_ID         4999u
#define FULL_ID_BASE   5000u
#define FULL_INLINE    0x200u
#define FULL_EXTENDED  0x80u

struct part {
	const uint8_t *p;
	uint32_t size;
	bool nsg;
	bool full;
};

/* A block's stored bytes: contiguous from off, or strided from off (NSG inline). */
struct loc {
	uint32_t off;
	uint32_t stored;
	bool strided;
};

static uint16_t u16(const uint8_t *p) {
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t u32(const uint8_t *p) {
	return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool header_ok(const uint8_t *h, uint32_t size, bool full) {
	static const uint8_t names[2][8] = {
	        {'E', 'E', 'L', 'I', 'T', 'E', 0, 0}, {'E', 'E', 'F', 'U', 'L', 'L', 0, 0}};

	/* A loop, not memcmp: the bootcore's service hook runs this before libc is reachable. */
	for (uint32_t i = 0; i < sizeof(names[0]); i++)
		if (h[i] != names[full][i])
			return false;
	if (u16(h + 10) != 0 || u32(h + 12) != MARKER)
		return false;
	for (uint32_t i = SG_HEADER; i < size; i++)
		if (h[i] != 0xFF)
			return false;
	return true;
}

static bool state_known(uint32_t s) {
	return s == STATE_FREE || s == STATE_WRITING || s == STATE_VALID || s == STATE_OBSOLETE;
}

static uint32_t align_data(uint32_t o) {
	return (o & CHUNK) == 0 ? o : o + CHUNK * 2 - (o & (CHUNK * 2 - 1));
}

static uint32_t strided(uint32_t o, uint32_t i) {
	return o + i + (((o & (CHUNK - 1)) + i) / CHUNK) * CHUNK;
}

static int locate(const struct part *pt, uint32_t at, struct loc *l) {
	const uint8_t *e = pt->p + at;

	if (!pt->nsg) {
		l->stored = u32(e + 8);
		l->off = u32(e + 12);
		l->strided = false;
		if (l->stored == 0 || l->off >= pt->size || l->stored > pt->size - l->off)
			return -EINVAL;
		return 0;
	}
	l->stored = pt->full ? u32(e + 8) : u16(e + 8);
	if (l->stored == 0)
		return -EINVAL;
	l->strided = l->stored <= (pt->full ? FULL_INLINE : EELITE_INLINE_MAX);
	if (!l->strided) {
		l->off = u32(e + 12);
		if (l->off >= pt->size || l->stored > pt->size - l->off)
			return -EINVAL;
		return 0;
	}
	uint32_t reserved = CHUNK + l->stored + (l->stored & ~(CHUNK - 1));
	if (at < reserved)
		return -EINVAL;
	l->off = align_data(at - reserved);
	return strided(l->off, l->stored - 1) < pt->size ? 0 : -EINVAL;
}

static uint8_t byte_at(const struct part *pt, const struct loc *l, uint32_t i) {
	return pt->p[l->strided ? strided(l->off, i) : l->off + i];
}

static int decode(const struct part *pt, uint32_t at, struct eelite_block *b) {
	struct loc l;
	int ret = locate(pt, at, &l);

	if (ret < 0)
		return ret;
	if (!pt->nsg) {
		b->data = pt->p + l.off;
		b->size = l.stored - 1;
		b->version = pt->p[l.off + b->size];
		return 0;
	}
	b->size = l.stored;
	b->version = pt->p[at + 7];
	if (!l.strided) {
		b->data = pt->p + l.off;
		return 0;
	}
	for (uint32_t i = 0; i < l.stored; i++)
		b->inline_data[i] = byte_at(pt, &l, i);
	b->data = b->inline_data;
	return 0;
}

/* SG: the first valid entry counts; NSG: the last one (older copies stay in the index). */
static int find_in(const struct part *pt, uint32_t id, uint32_t *entry, bool *found) {
	uint32_t es = pt->nsg ? NSG_ENTRY : SG_ENTRY;
	uint32_t count = pt->size / es - 1;

	*found = false;
	for (uint32_t n = 1; n <= count; n++) {
		uint32_t at = pt->size - es * n - (pt->nsg ? es : 0);
		const uint8_t *e = pt->p + at;
		uint32_t state = u32(e) & STATE_MASK;

		if (!state_known(state)) {
			if (!pt->nsg)
				return -EINVAL;
			continue;
		}
		if (!pt->nsg && state == STATE_FREE)
			break;
		if (state != STATE_VALID)
			continue;
		uint32_t eid = pt->nsg && !pt->full ? u16(e + 4) : u32(e + 4);
		if (eid > (pt->full ? UINT32_MAX - FULL_ID_BASE : MAX_ID)) {
			if (!pt->nsg)
				return -EINVAL;
			continue;
		}
		if (eid + (pt->full ? FULL_ID_BASE : 0u) != id)
			continue;
		struct loc l;
		int ret = locate(pt, at, &l);
		if (ret < 0)
			return ret;
		*entry = at;
		*found = true;
		if (!pt->nsg)
			break;
	}
	return 0;
}

static int find(const uint8_t *region, uint32_t size, bool full, uint32_t id, struct part *out,
        uint32_t *entry) {
	for (uint32_t off = 0; off + PART_BLOCK <= size; off += PART_BLOCK) {
		struct part pt;

		if (off + SG_SIZE <= size && header_ok(region + off, SG_HEADER, full)) {
			pt = (struct part){region + off, SG_SIZE, false, full};
		} else if (off >= PART_BLOCK * 3 &&
		           header_ok(region + off + PART_BLOCK - NSG_HEADER, NSG_HEADER, full)) {
			pt = (struct part){region + off - PART_BLOCK * 3, NSG_SIZE, true, full};
		} else {
			continue;
		}
		bool found;
		int ret = find_in(&pt, id, entry, &found);
		if (ret < 0)
			return ret;
		if (found) {
			*out = pt;
			return 0;
		}
	}
	return -ENOENT;
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	struct part pt;
	uint32_t at;
	int ret = find(region, size, false, id, &pt, &at);

	return ret < 0 ? ret : decode(&pt, at, b);
}

const uint8_t *eelite_flat(const uint8_t *region, uint32_t size, uint32_t id, uint32_t *len) {
	struct part pt;
	struct loc l;
	uint32_t at;

	if (find(region, size, false, id, &pt, &at) < 0 || locate(&pt, at, &l) < 0)
		return NULL;
	*len = pt.nsg ? l.stored : l.stored - 1;
	if (l.strided && (l.off & (CHUNK - 1)) + l.stored > CHUNK)
		return NULL;
	return pt.p + l.off;
}

int eefull_read(const uint8_t *region, uint32_t size, uint32_t id, uint8_t *buf, uint32_t max,
        uint32_t *len, uint8_t *version) {
	struct part pt;
	struct loc l;
	uint32_t at;
	int ret = find(region, size, true, id, &pt, &at);

	if (ret < 0)
		return ret;
	ret = locate(&pt, at, &l);
	if (ret < 0)
		return ret;
	uint8_t v = byte_at(&pt, &l, 0);
	uint32_t meta = (v & FULL_EXTENDED) != 0 && v != 0xFF ? 6u : 1u;
	if (l.stored < meta)
		return -EINVAL;
	*version = v;
	*len = l.stored - meta;
	if (*len > max)
		return -ENOSPC;
	for (uint32_t i = 0; i < *len; i++)
		buf[i] = byte_at(&pt, &l, 1u + i);
	return 0;
}
