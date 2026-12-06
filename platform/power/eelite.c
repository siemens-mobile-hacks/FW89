/* SPDX-License-Identifier: MIT */
/*
 * EELITE block lookup (eelite.h). The partition and index format is the one the bsp's EEPROM
 * parser reads (unit/eeprom.c, MIT, pmb887x-dev, Copyright (c) 2016-2026), written up in
 * doc/hw/battery.md; this is FW89's own reader for the EELITE partition only.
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

struct part {
	const uint8_t *p;
	uint32_t size;
	bool nsg;
};

static uint16_t u16(const uint8_t *p) {
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t u32(const uint8_t *p) {
	return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool header_ok(const uint8_t *h, uint32_t size) {
	static const uint8_t name[8] = {'E', 'E', 'L', 'I', 'T', 'E', 0, 0};

	if (memcmp(h, name, sizeof(name)) != 0 || u16(h + 10) != 0 || u32(h + 12) != MARKER)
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

static int decode(const struct part *pt, uint32_t at, struct eelite_block *b) {
	const uint8_t *e = pt->p + at;

	if (!pt->nsg) {
		uint32_t stored = u32(e + 8), off = u32(e + 12);

		if (stored == 0 || off >= pt->size || stored > pt->size - off)
			return -EINVAL;
		b->data = pt->p + off;
		b->size = stored - 1;
		b->version = pt->p[off + b->size];
		return 0;
	}
	uint32_t stored = u16(e + 8);
	if (stored == 0)
		return -EINVAL;
	b->size = stored;
	b->version = e[7];
	if (stored > EELITE_INLINE_MAX) {
		uint32_t off = u32(e + 12);

		if (off >= pt->size || stored > pt->size - off)
			return -EINVAL;
		b->data = pt->p + off;
		return 0;
	}
	uint32_t reserved = CHUNK + stored + (stored & ~(CHUNK - 1));
	if (at < reserved)
		return -EINVAL;
	uint32_t off = align_data(at - reserved);
	for (uint32_t i = 0; i < stored; i++) {
		uint32_t o = strided(off, i);

		if (o >= pt->size)
			return -EINVAL;
		b->inline_data[i] = pt->p[o];
	}
	b->data = b->inline_data;
	return 0;
}

/* SG: the first valid entry counts; NSG: the last one (older copies stay in the index). */
static int find_in(const struct part *pt, uint32_t id, struct eelite_block *b, bool *found) {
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
		uint32_t eid = pt->nsg ? u16(e + 4) : u32(e + 4);
		if (eid > MAX_ID) {
			if (!pt->nsg)
				return -EINVAL;
			continue;
		}
		if (eid != id)
			continue;
		int ret = decode(pt, at, b);
		if (ret < 0)
			return ret;
		*found = true;
		if (!pt->nsg)
			break;
	}
	return 0;
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	for (uint32_t off = 0; off + PART_BLOCK <= size; off += PART_BLOCK) {
		struct part pt;

		if (off + SG_SIZE <= size && header_ok(region + off, SG_HEADER)) {
			pt = (struct part){region + off, SG_SIZE, false};
		} else if (off >= PART_BLOCK * 3 &&
		           header_ok(region + off + PART_BLOCK - NSG_HEADER, NSG_HEADER)) {
			pt = (struct part){region + off - PART_BLOCK * 3, NSG_SIZE, true};
		} else {
			continue;
		}
		bool found;
		int ret = find_in(&pt, id, b, &found);
		if (ret < 0)
			return ret;
		if (found)
			return 0;
	}
	return -ENOENT;
}
