/* SPDX-License-Identifier: MIT */
/*
 * platform/power/eefull_write.c (doc/hw/eefull-write.md): the plan and the stock's program order
 * on made-up NSG partitions laid out as the stock lays them, replayed on a model of the NOR
 * (programs only clear bits; fact 16: only A halves, a 1 KiB region never gets B-half data), then
 * read back with eefull_read(). With FW89_FULLFLASH_E71 set, the E71's own EEFULL: the plan must
 * be the record the stock itself writes next (the emulator trace, fact 6), and the result must
 * read back. No stock bytes in the test.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "eefull_write.h"
#include "eelite.h"

#include "check.h"

#define PART   0x40000u
#define REGION (2 * PART)

static uint8_t flash[REGION], before[REGION];
static unsigned violations;

static void put32(uint8_t *p, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

/* ---- the NOR model ---- */

static void nor_program(uint32_t off, const uint8_t *src, uint32_t len) {
	for (uint32_t i = 0; i < len; i++) {
		uint32_t a = off + i;
		if ((src[i] & flash[a]) != src[i]) /* a bit that would have to go 0 -> 1 */
			violations++;
		if (a % 32 >= 16 && src[i] != 0xFF) /* B-half data: object mode */
			violations++;
		flash[a] &= src[i];
	}
}

static int op_word(void *ctx, uint32_t off, uint16_t v) {
	uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
	(void)ctx;
	CHECK(off % 2 == 0);
	nor_program(off, b, 2);
	return 0;
}

static int op_program(void *ctx, uint32_t off, const uint8_t *src, uint32_t len) {
	(void)ctx;
	CHECK(off % 2 == 0 && len % 2 == 0 && off / 1024 == (off + len - 1) / 1024);
	nor_program(off, src, len);
	return 0;
}

static const struct eefull_ops ops = {op_word, op_program, NULL};

/* ---- partitions as the stock lays them (doc/hw/eefull-write.md fact 5) ---- */

struct builder {
	uint8_t *p;
	uint32_t at, mark;
};

static void part_init(struct builder *b, uint8_t *p) {
	static const uint8_t header[16] = {
	        'E', 'E', 'F', 'U', 'L', 'L', 0, 0, 0xFF, 0xFF, 0, 0, 0xF0, 0xFF, 0xFF, 0xFF};
	memset(p, 0xFF, PART);
	memcpy(p + PART - 32, header, sizeof(header));
	b->p = p;
	b->at = PART - 64;
	b->mark = 0;
}

static uint32_t strided(uint32_t o, uint32_t i) {
	return o + i + (((o & 15) + i) / 16) * 16;
}

/* An inline block: version byte, then data. */
static void add_inline(struct builder *b, uint32_t id, uint16_t state, uint8_t version,
        const uint8_t *data, uint32_t len) {
	uint32_t stored = len + 1;
	uint8_t *e = b->p + b->at;
	put32(e, 0xFFFF0000u | state);
	put32(e + 4, id - 5000);
	put32(e + 8, stored);
	put32(e + 12, b->mark);
	uint32_t off = b->at - (16 + stored + (stored & ~15u));
	if (off & 16)
		off += 32 - (off & 31);
	for (uint32_t i = 0; i < stored; i++)
		b->p[strided(off, i)] = i ? data[i - 1] : version;
	b->at -= 32 * (1 + (stored + 15) / 16);
}

/* An external block: whole KiB at the watermark, the rest (at most 0x200) with its entry. */
static void add_external(struct builder *b, uint32_t id, uint16_t state, uint32_t stored) {
	uint8_t *e = b->p + b->at;
	put32(e, 0xFFFF0000u | state);
	put32(e + 4, id - 5000);
	put32(e + 8, stored);
	put32(e + 12, b->mark);
	uint32_t tail = stored % 1024, kib = stored / 1024;
	if (tail > 0x200) {
		tail = 0;
		kib++;
	}
	memset(b->p + b->mark, 0x5A, kib * 1024);
	b->mark += kib * 1024;
	for (uint32_t k = 0; k < (tail + 15) / 16; k++)
		memset(b->p + b->at - 32 * (k + 1), 0x3C, 16);
	b->at -= 32 * (1 + (tail + 15) / 16);
}

/* Records until no copy of a 20-byte block fits: external ones, then small inline ones. */
static void fill(struct builder *b) {
	static const uint8_t one[1] = {0x42};
	while (b->at - b->mark >= 0xE00 + 64)
		add_external(b, 5168, EEFULL_STATE_OBSOLETE, 3309);
	while (b->at - b->mark >= 64)
		add_inline(b, 5300, EEFULL_STATE_OBSOLETE, 0, one, sizeof(one));
}

static uint8_t range_block[20];

static void range_init(uint16_t start) {
	for (unsigned i = 0; i < sizeof(range_block); i++)
		range_block[i] = (uint8_t)(0x10 + i);
	range_block[0x12] = (uint8_t)start;
	range_block[0x13] = (uint8_t)(start >> 8);
}

/* Partition 0: some blocks and an external one; partition 1 holds 5436 (an obsolete copy, then
 * the valid one), others after it. */
static void build(bool full1) {
	struct builder b0, b1;
	static const uint8_t small[3] = {1, 2, 3}, other[10] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0};

	part_init(&b0, flash);
	add_inline(&b0, 5011, EEFULL_STATE_VALID, 1, small, sizeof(small));
	add_external(&b0, 5168, EEFULL_STATE_OBSOLETE, 3309);
	add_inline(&b0, 5009, EEFULL_STATE_VALID, 0, other, sizeof(other));
	add_external(&b0, 5079, EEFULL_STATE_VALID, 16385);
	add_inline(&b0, 5012, EEFULL_STATE_OBSOLETE, 0, other, 4);

	part_init(&b1, flash + PART);
	range_init(25);
	add_inline(&b1, 5436, EEFULL_STATE_OBSOLETE, 1, range_block, sizeof(range_block));
	add_inline(&b1, 5436, EEFULL_STATE_VALID, 1, range_block, sizeof(range_block));
	add_inline(&b1, 5097, EEFULL_STATE_VALID, 1, other, 6);
	if (full1)
		fill(&b1);
}

static uint16_t read_start(void) {
	uint8_t buf[64], version = 0;
	uint32_t len = 0;
	CHECK_INT(eefull_read(flash, REGION, 5436, buf, sizeof(buf), &len, &version), 0);
	CHECK_INT(len, 20);
	CHECK_INT(version, 1);
	return (uint16_t)(buf[0x12] | buf[0x13] << 8);
}

/* Every byte outside the plan's record and the old entry's state word is as before. */
static void check_untouched(const struct eefull_plan *pl) {
	for (uint32_t a = 0; a < REGION; a++) {
		bool rec = a >= pl->data && a < pl->entry + 32;
		bool old = a >= pl->old_entry && a < pl->old_entry + 2;
		if (!rec && !old && flash[a] != before[a]) {
			CHECK(!"a byte outside the record changed");
			printf("  at 0x%x\n", a);
			return;
		}
	}
}

static void test_same_partition(void) {
	struct eefull_plan pl;
	uint8_t v[2] = {26, 0};

	build(false);
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(read_start(), 25);
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), 0);
	CHECK(pl.entry >= PART && pl.old_entry >= PART); /* stays in partition 1 */
	CHECK_INT(pl.segs, 2);
	CHECK_INT(pl.data, pl.entry - 64);
	violations = 0;
	CHECK_INT(eefull_apply(&pl, &ops), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), 26);
	check_untouched(&pl);
	/* The rest of the block is as it was; the old entry is obsolete. */
	uint8_t buf[64], version;
	uint32_t len;
	CHECK_INT(eefull_read(flash, REGION, 5436, buf, sizeof(buf), &len, &version), 0);
	CHECK(memcmp(buf, range_block, 0x12) == 0 && buf[0x13] == 0);
	CHECK_INT(flash[pl.old_entry] | flash[pl.old_entry + 1] << 8, EEFULL_STATE_OBSOLETE);
	/* Again: the next copy goes below this one; the same value is no write. */
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), 1);
	v[0] = 24;
	struct eefull_plan pl2;
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl2), 0);
	CHECK_INT(pl2.old_entry, pl.entry);
	CHECK_INT(pl2.entry, pl.data - 32);
	CHECK_INT(eefull_apply(&pl2, &ops), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), 24);
	/* The other blocks read as before. */
	uint8_t a[16], c[16];
	uint32_t la, lc;
	uint8_t va, vc;
	CHECK_INT(eefull_read(flash, REGION, 5009, a, sizeof(a), &la, &va), 0);
	CHECK_INT(eefull_read(before, REGION, 5009, c, sizeof(c), &lc, &vc), 0);
	CHECK(la == lc && va == vc && memcmp(a, c, la) == 0);
}

static void test_other_partition(void) {
	struct eefull_plan pl;
	uint8_t v[2] = {27, 0};

	build(true);
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(read_start(), 25);
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), 0);
	CHECK(pl.entry < PART && pl.old_entry >= PART); /* partition 1 is full: partition 0 */
	violations = 0;
	CHECK_INT(eefull_apply(&pl, &ops), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), 27);
	check_untouched(&pl);
}

static void test_refusals(void) {
	struct eefull_plan pl;
	uint8_t v[2] = {26, 0};

	build(false);
	CHECK_INT(eefull_plan(flash, REGION, 5437, 0x12, v, 2, &pl), -ENOENT);
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x13, v, 2, &pl), -EINVAL); /* past the block */
	CHECK_INT(eefull_plan(flash, REGION, 5079, 0, v, 2, &pl), -EINVAL);    /* external */
	/* A second valid copy (at partition 1's next entry; its watermark is 0). */
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), 0);
	struct builder b1 = {flash + PART, pl.entry - PART, 0};
	add_inline(&b1, 5436, EEFULL_STATE_VALID, 1, range_block, sizeof(range_block));
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), -EINVAL);
	/* A walk that doesn't fit the stock's layout: a stray byte in the free gap. */
	memcpy(flash, before, sizeof(flash));
	flash[PART + 0x20000] = 0x00;
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), -EINVAL);
	/* Both partitions full. */
	build(true);
	struct builder f;
	part_init(&f, flash);
	fill(&f);
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), -ENOSPC);
}

static void test_fullflash(void) {
	const char *path = getenv("FW89_FULLFLASH_E71");
	if (!path || !*path) {
		printf("test_eefull_write: FW89_FULLFLASH_E71 not set, the E71 check skipped\n");
		return;
	}
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL);
	if (!f)
		return;
	CHECK_INT(fseek(f, 0x3F40000, SEEK_SET), 0);
	CHECK_INT(fread(flash, 1, REGION, f), REGION);
	fclose(f);
	memcpy(before, flash, sizeof(flash));
	uint16_t start = read_start();
	uint8_t v[2] = {(uint8_t)(start + 1), (uint8_t)((start + 1) >> 8)};
	struct eefull_plan pl;
	CHECK_INT(eefull_plan(flash, REGION, 5436, 0x12, v, 2, &pl), 0);
	/* Partition 1 (5436's) is full; partition 0's next record is at 0x26900, watermark 0x13400:
	 * where the stock E71 writes its next record (fact 6). */
	CHECK_INT(pl.entry, 0x26900);
	CHECK_INT(pl.fields[8] | pl.fields[9] << 8 | pl.fields[10] << 16, 0x13400);
	violations = 0;
	CHECK_INT(eefull_apply(&pl, &ops), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), start + 1);
	check_untouched(&pl);
}

int main(void) {
	test_same_partition();
	test_other_partition();
	test_refusals();
	test_fullflash();
	return check_result("test_eefull_write");
}
