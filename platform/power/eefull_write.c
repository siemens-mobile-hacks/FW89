/* SPDX-License-Identifier: MIT */
/* The plan of a new EEFULL block copy (eefull_write.h; doc/hw/eefull-write.md). */
#include <errno.h>
#include <stddef.h>
#include <string.h>

#include "eefull_write.h"

#define PART_BLOCK   0x10000u
#define PART_SIZE    (PART_BLOCK * 4)
#define HEADER       32u
#define CHUNK        16u
#define EXT_UNIT     1024u
#define FULL_ID_BASE 5000u
#define MAX_PARTS    4u

static uint32_t u32(const uint8_t *p) {
	return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static bool header_ok(const uint8_t *h) {
	static const uint8_t name[8] = {'E', 'E', 'F', 'U', 'L', 'L', 0, 0};

	if (memcmp(h, name, sizeof(name)) != 0 || h[10] != 0 || h[11] != 0 ||
	        u32(h + 12) != 0xFFFFFFF0u)
		return false;
	for (uint32_t i = 16; i < HEADER; i++)
		if (h[i] != 0xFF)
			return false;
	return true;
}

/* The part of a block's bytes kept with its entry (fact 5): all of an inline one; of a larger
 * one what is left past whole KiB, unless that is more than 0x200 (then a KiB more outside). */
static uint32_t tail_of(uint32_t stored) {
	if (stored <= EEFULL_INLINE_MAX)
		return stored;
	uint32_t t = stored % EXT_UNIT;
	return t <= EEFULL_INLINE_MAX ? t : 0;
}

static uint32_t ext_of(uint32_t stored) {
	if (stored <= EEFULL_INLINE_MAX)
		return 0;
	return (stored / EXT_UNIT + (stored % EXT_UNIT > EEFULL_INLINE_MAX)) * EXT_UNIT;
}

static uint32_t segs_of(uint32_t bytes) {
	return (bytes + CHUNK - 1) / CHUNK;
}

/* Where an inline block's byte 0 lies for the entry at `at` (platform/power/eelite.c locate()):
 * its bytes then take 16 of every 32, ending at the entry. */
static uint32_t data_start(uint32_t at, uint32_t stored) {
	uint32_t off = at - (CHUNK + stored + (stored & ~(CHUNK - 1)));

	return (off & CHUNK) == 0 ? off : off + CHUNK * 2 - (off & (CHUNK * 2 - 1));
}

static uint32_t strided(uint32_t o, uint32_t i) {
	return o + i + (((o & (CHUNK - 1)) + i) / CHUNK) * CHUNK;
}

struct part {
	uint32_t base;     /* in the region */
	uint32_t frontier; /* the next entry's offset in the partition */
	uint32_t mark;     /* the external data's end */
};

/*
 * Walks a partition's records from the top as the stock lays them (fact 5): each entry's +12 is
 * the watermark of the external data then (an external block's own offset there), every entry
 * is a known state with an erased B half, the walk ends on an erased entry, and everything
 * between the watermark and that entry is erased. Collects the valid copies of id.
 */
static int walk(const uint8_t *p, struct part *pt, uint32_t id, uint32_t *copies, uint32_t *copy) {
	uint32_t at = PART_SIZE - HEADER * 2, mark = 0;

	for (;;) {
		const uint8_t *e = p + at;
		uint32_t state = u32(e);

		if (state == 0xFFFFFFFFu)
			break;
		uint16_t lo = (uint16_t)state;
		if (state >> 16 != 0xFFFFu ||
		        (lo != EEFULL_STATE_ALLOC && lo != EEFULL_STATE_WRITING &&
		                lo != EEFULL_STATE_VALID && lo != EEFULL_STATE_OBSOLETE))
			return -EINVAL;
		for (uint32_t i = CHUNK; i < EEFULL_SEG; i++)
			if (e[i] != 0xFF)
				return -EINVAL;
		uint32_t eid = u32(e + 4), stored = u32(e + 8), w = u32(e + 12);
		if (stored == 0 || stored > PART_SIZE || w != mark)
			return -EINVAL;
		mark += ext_of(stored);
		if (lo == EEFULL_STATE_VALID && eid + FULL_ID_BASE == id) {
			(*copies)++;
			*copy = pt->base + at;
		}
		uint32_t step = EEFULL_SEG * (1 + segs_of(tail_of(stored)));
		if (at < step || at - step < mark)
			return -EINVAL;
		at -= step;
	}
	for (uint32_t i = mark; i < at + EEFULL_SEG; i++)
		if (p[i] != 0xFF)
			return -EINVAL;
	pt->frontier = at;
	pt->mark = mark;
	return 0;
}

int eefull_plan(const uint8_t *region, uint32_t size, uint32_t id, uint32_t offset,
        const uint8_t *src, uint32_t len, struct eefull_plan *plan) {
	struct part parts[MAX_PARTS];
	uint32_t nparts = 0, copies = 0, copy = 0;

	for (uint32_t off = PART_BLOCK * 3; off + PART_BLOCK <= size && nparts < MAX_PARTS;
	        off += PART_BLOCK) {
		if (!header_ok(region + off + PART_BLOCK - HEADER))
			continue;
		struct part *pt = &parts[nparts];
		pt->base = off - PART_BLOCK * 3;
		int ret = walk(region + pt->base, pt, id, &copies, &copy);
		if (ret < 0)
			return ret;
		nparts++;
	}
	if (copies == 0)
		return nparts ? -ENOENT : -EINVAL;
	if (copies > 1)
		return -EINVAL;

	const uint8_t *old = region + copy;
	uint32_t stored = u32(old + 8);
	if (stored > EEFULL_INLINE_MAX || len == 0)
		return -EINVAL;
	uint8_t bytes[EEFULL_INLINE_MAX];
	uint32_t from = data_start(copy, stored);
	for (uint32_t i = 0; i < stored; i++)
		bytes[i] = region[strided(from, i)];
	/* The version byte, then the data; a version with bit 7 has 5 more bytes the stock keeps
	 * (eelite.c eefull_read()): not one this writes. */
	if ((bytes[0] & 0x80) && bytes[0] != 0xFF)
		return -EINVAL;
	if (offset > stored - 1 || len > stored - 1 - offset)
		return -EINVAL;
	if (memcmp(bytes + 1 + offset, src, len) == 0)
		return 1;
	memcpy(bytes + 1 + offset, src, len);

	uint32_t segs = segs_of(stored), need = EEFULL_SEG * segs;
	const struct part *dest = NULL;
	for (uint32_t i = 0; i < nparts && !dest; i++)
		if (copy >= parts[i].base && copy - parts[i].base < PART_SIZE &&
		        parts[i].frontier - parts[i].mark >= need)
			dest = &parts[i];
	for (uint32_t i = 0; i < nparts && !dest; i++)
		if (parts[i].frontier - parts[i].mark >= need)
			dest = &parts[i];
	if (!dest)
		return -ENOSPC;

	memset(plan, 0xFF, sizeof(*plan));
	plan->entry = dest->base + dest->frontier;
	plan->old_entry = copy;
	plan->segs = segs;
	plan->data = plan->entry - need;
	plan->free_after = dest->frontier - dest->mark - need;
	put32(plan->fields, id - FULL_ID_BASE);
	put32(plan->fields + 4, stored);
	put32(plan->fields + 8, dest->mark);
	uint32_t to = data_start(plan->entry, stored);
	for (uint32_t i = 0; i < stored; i++) {
		uint32_t a = strided(to, i) - plan->data;
		if (a >= need || a % EEFULL_SEG >= CHUNK)
			return -EINVAL;
		plan->a_half[a / EEFULL_SEG][a % EEFULL_SEG] = bytes[i];
	}
	return 0;
}

int eefull_apply(const struct eefull_plan *plan, const struct eefull_ops *ops) {
	int ret = ops->word(ops->ctx, plan->entry, EEFULL_STATE_ALLOC);

	if (ret == 0)
		ret = ops->program(ops->ctx, plan->entry + 4, plan->fields, sizeof(plan->fields));
	if (ret == 0)
		ret = ops->word(ops->ctx, plan->entry, EEFULL_STATE_WRITING);
	for (uint32_t k = 0; ret == 0 && k < plan->segs; k++)
		ret = ops->program(ops->ctx, plan->data + EEFULL_SEG * k, plan->a_half[k], CHUNK);
	if (ret == 0)
		ret = ops->word(ops->ctx, plan->entry, EEFULL_STATE_VALID);
	if (ret == 0)
		ret = ops->word(ops->ctx, plan->old_entry, EEFULL_STATE_OBSOLETE);
	return ret;
}
