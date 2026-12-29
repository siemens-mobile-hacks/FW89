/* SPDX-License-Identifier: MIT */
/*
 * platform/power/eefull_write.c over sieeeprom (doc/hw/eefull-write.md): FW89's write policy and
 * the stock's program order on made-up NSG partitions laid out as the stock lays them, on a model
 * of the NOR (programs only clear bits; fact 16: only A halves, a 1 KiB region never gets B-half
 * data), with every program checked against the window the write opened, then read back with
 * eefull_read(), which also reads blocks with data units and an inline tail (the old reader's
 * bug). With FW89_FULLFLASH_E71 set, the E71's own EEFULL: the record goes where the stock itself
 * writes its next one (the emulator trace, fact 6). No stock bytes in the test.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "eefull_write.h"
#include "eelite.h"

#include "check.h"

#define PART   0x40000u
#define REGION (2 * PART)

static uint8_t flash[REGION], before[REGION];
static unsigned violations, opens, closes, programs;
static uint32_t win_rec, win_len, win_state;
static struct eefull_range win[EEFULL_WINDOW_MAX];
static unsigned nwin;
static bool win_open;
static bool sg;             /* the SG layout (S75): no A-half rule, 64-byte program pieces */
static uint32_t region = REGION;
static int fail_at = -1;
static char order[64];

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
		if (!sg && a % 32 >= 16 && src[i] != 0xFF) /* B-half data: object mode */
			violations++;
		flash[a] &= src[i];
	}
}

static bool in_window(uint32_t off, uint32_t len) {
	for (unsigned i = 0; win_open && i < nwin; i++)
		if (off >= win[i].off && off + len <= win[i].off + win[i].len)
			return true;
	return false;
}

/* ELKA: the record and the old state word; SG: the data, the entry and the old state word. */
static int op_open(void *ctx, const struct eefull_range *r, unsigned n) {
	(void)ctx;
	opens++;
	CHECK(n == (sg ? 3u : 2u));
	nwin = n;
	memcpy(win, r, n * sizeof(*r));
	win_rec = r[0].off;
	win_len = r[0].len;
	win_state = r[n - 1].off;
	CHECK_INT(r[n - 1].len, sg ? 4 : 2);
	win_open = true;
	return 0;
}

static int op_close(void *ctx) {
	(void)ctx;
	closes++;
	win_open = false;
	return 0;
}

static int op_word(void *ctx, uint32_t off, uint16_t v) {
	uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
	(void)ctx;
	CHECK(off % 2 == 0);
	CHECK(in_window(off, 2));
	if ((int)programs++ == fail_at)
		return -77;
	if (programs < sizeof(order))
		order[programs - 1] = v == 0xFFFC   ? 'A'
		                      : v == 0xFFF0 ? 'W'
		                      : v == 0xFFC0 ? 'V'
		                      : v == 0xFF00 ? 'O'
		                                    : '?';
	nor_program(off, b, 2);
	return 0;
}

static int op_program(void *ctx, uint32_t off, const uint8_t *src, uint32_t len) {
	(void)ctx;
	uint32_t piece = sg ? 64 : 16;
	CHECK(off % 2 == 0 && len % 2 == 0 && off / piece == (off + len - 1) / piece);
	/* An SG state: the whole word at the entry or the old one, its high half FFFF. */
	bool st = sg && len == 4 && (off == win[1].off || off == win[2].off);
	CHECK(!st || (src[2] == 0xFF && src[3] == 0xFF));
	CHECK(in_window(off, len));
	if ((int)programs++ == fail_at)
		return -77;
	if (programs < sizeof(order))
		order[programs - 1] = !st ? 'D'
		                      : src[0] == 0xFC ? 'A'
		                      : src[0] == 0xF0 ? 'W'
		                      : src[0] == 0xC0 ? 'V'
		                      : src[0] == 0x00 ? 'O'
		                                       : '?';
	nor_program(off, src, len);
	return 0;
}

static const struct eefull_ops ops = {op_open, op_word, op_program, op_close, NULL};

static void reset_ops(void) {
	opens = closes = programs = violations = 0;
	memset(order, 0, sizeof(order));
	fail_at = -1;
}

static int write_start(uint16_t v16) {
	uint8_t v[2] = {(uint8_t)v16, (uint8_t)(v16 >> 8)};
	int op_err = 0;
	int ret = eefull_write(flash, REGION, 5436, 0x12, v, 2, &ops, &op_err);
	CHECK(opens == closes);
	return ret;
}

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

/* Obsolete records until less than leave bytes plus a 20-byte block's copy fit. */
static void fill(struct builder *b, uint32_t leave) {
	static const uint8_t one[1] = {0x42};
	while (b->at - b->mark >= 0xE00 + 64 + leave)
		add_external(b, 5168, 0xFF00u, 3309);
	while (b->at - b->mark >= 64 + leave)
		add_inline(b, 5300, 0xFF00u, 0, one, sizeof(one));
}

static uint8_t range_block[20];

static void range_init(uint16_t start) {
	for (unsigned i = 0; i < sizeof(range_block); i++)
		range_block[i] = (uint8_t)(0x10 + i);
	range_block[0x12] = (uint8_t)start;
	range_block[0x13] = (uint8_t)(start >> 8);
}

/* Partition 0: some blocks and an external one; partition 1 holds 5436 (an obsolete copy, then
 * the valid one), others after it, then obsolete records until fill1 bytes are left (none when
 * fill1 is NO_FILL). */
#define NO_FILL 0xFFFFFFFFu

static void build(uint32_t fill1) {
	struct builder b0, b1;
	static const uint8_t small[3] = {1, 2, 3}, other[10] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0};

	part_init(&b0, flash);
	add_inline(&b0, 5011, 0xFFC0u, 1, small, sizeof(small));
	add_external(&b0, 5168, 0xFF00u, 3309);
	add_inline(&b0, 5009, 0xFFC0u, 0, other, sizeof(other));
	add_external(&b0, 5079, 0xFFC0u, 16385);
	add_inline(&b0, 5012, 0xFF00u, 0, other, 4);

	part_init(&b1, flash + PART);
	range_init(25);
	add_inline(&b1, 5436, 0xFF00u, 1, range_block, sizeof(range_block));
	add_inline(&b1, 5436, 0xFFC0u, 1, range_block, sizeof(range_block));
	add_inline(&b1, 5097, 0xFFC0u, 1, other, 6);
	if (fill1 != NO_FILL)
		fill(&b1, fill1);
}

static uint16_t read_start(void) {
	uint8_t buf[64], version = 0;
	uint32_t len = 0;
	CHECK_INT(eefull_read(flash, REGION, 5436, buf, sizeof(buf), &len, &version), 0);
	CHECK_INT(len, 20);
	CHECK_INT(version, 1);
	return (uint16_t)(buf[0x12] | buf[0x13] << 8);
}

/* Every byte outside the window's ranges is as before. */
static void check_untouched(void) {
	for (uint32_t a = 0; a < region; a++) {
		bool in = false;
		for (unsigned i = 0; i < nwin; i++)
			in |= a >= win[i].off && a < win[i].off + win[i].len;
		if (!in && flash[a] != before[a]) {
			CHECK(!"a byte outside the record changed");
			printf("  at 0x%x\n", a);
			return;
		}
	}
}

/* A record goes to the fullest partition with room for it (sieffs B1): here partition 0. */
static void test_fullest_partition(void) {
	build(NO_FILL);
	memcpy(before, flash, sizeof(flash));
	reset_ops();
	CHECK_INT(write_start(26), 0);
	CHECK(win_rec < PART && win_state >= PART);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), 26);
	check_untouched();
}

/* Partition 1, 5436's own, is the fullest but has room. */
static void test_same_partition(void) {
	build(0x2000);
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(read_start(), 25);
	reset_ops();
	CHECK_INT(write_start(26), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(opens, 1);
	CHECK(win_rec >= PART && win_state >= PART); /* stays in partition 1 */
	CHECK_INT(win_len, 96);                      /* the entry and two A halves of data */
	/* The stock's order (fact 4): allocated, the fields, writing, the data, valid, obsolete. */
	CHECK(strcmp(order, "ADWDDVO") == 0);
	CHECK_INT(read_start(), 26);
	check_untouched();
	/* The rest of the block is as it was; the old entry is obsolete. */
	uint8_t buf[64], version;
	uint32_t len;
	CHECK_INT(eefull_read(flash, REGION, 5436, buf, sizeof(buf), &len, &version), 0);
	CHECK(memcmp(buf, range_block, 0x12) == 0 && buf[0x13] == 0);
	CHECK_INT(flash[win_state] | flash[win_state + 1] << 8, 0xFF00u);
	/* Again: the next copy goes below this one; the same value is no write. */
	uint32_t rec = win_rec, entry = win_rec + win_len - 32;
	reset_ops();
	CHECK_INT(write_start(26), 1);
	CHECK_INT(opens, 0);
	CHECK_INT(write_start(24), 0);
	CHECK_INT(win_state, entry);
	CHECK_INT(win_rec + win_len, rec);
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
	build(0);
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(read_start(), 25);
	reset_ops();
	CHECK_INT(write_start(27), 0);
	CHECK(win_rec < PART && win_state >= PART); /* partition 1 is full: partition 0 */
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), 27);
	check_untouched();
}

/* A failing program stops the write; the window closes and the old value still reads. */
static void test_failure(void) {
	for (int k = 0; k < 7; k++) {
		build(0x2000);
		reset_ops();
		fail_at = k;
		uint8_t v[2] = {26, 0};
		int op_err = 0;
		CHECK_INT(eefull_write(flash, REGION, 5436, 0x12, v, 2, &ops, &op_err), -EIO);
		CHECK_INT(op_err, -77);
		CHECK_INT(closes, 1);
		CHECK(!win_open);
		/* The last step failing leaves two valid copies: the stock keeps the old one. */
		CHECK_INT(read_start(), 25);
	}
}

static void test_refusals(void) {
	uint8_t v[2] = {26, 0};
	int op_err;

	build(0x2000);
	reset_ops();
	CHECK_INT(eefull_write(flash, REGION, 5437, 0x12, v, 2, &ops, &op_err), -ENOENT);
	CHECK_INT(eefull_write(flash, REGION, 5436, 0x13, v, 2, &ops, &op_err), -EINVAL); /* past it */
	CHECK_INT(eefull_write(flash, REGION, 5079, 0, v, 2, &ops, &op_err), -EINVAL);    /* units */
	CHECK_INT(opens, 0);
	/* A second valid copy (at partition 1's next entry): the stock's mount obsoletes one first. */
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(write_start(26), 0);
	uint32_t next = win_rec - 32;
	memcpy(flash, before, sizeof(flash));
	struct builder b1 = {flash + PART, next + 96 - PART, 0};
	add_inline(&b1, 5436, 0xFFC0u, 1, range_block, sizeof(range_block));
	reset_ops();
	CHECK_INT(write_start(26), -EINVAL);
	/* A byte the new record needs isn't erased. */
	memcpy(flash, before, sizeof(flash));
	flash[next + 96 - 64 + 12] = 0x00;
	CHECK_INT(write_start(26), -EINVAL);
	CHECK_INT(opens, 0);
	/* Both partitions full: only the stock's reclaim makes room, and FW89 doesn't reclaim. */
	build(0);
	struct builder f;
	part_init(&f, flash);
	fill(&f, 0);
	CHECK_INT(write_start(26), -ENOSPC);
	CHECK_INT(opens, 0);
}

/* A block with data units and an inline tail (doc/format.md S5 in sieeeprom): the head at the
 * entry's +12, the last 16 bytes in the slot under the entry, the first ones right-aligned in the
 * slot under that. The old reader read it as one run from +12. */
static void test_external_read(void) {
	struct builder b;
	static uint8_t rec[1024 + 20], buf[2048];
	uint8_t version;
	uint32_t len;

	part_init(&b, flash);
	part_init(&b, flash + PART);
	b.p = flash;
	for (unsigned i = 0; i < sizeof(rec); i++)
		rec[i] = (uint8_t)(i * 7 + 3);
	rec[0] = 2;
	uint8_t *e = flash + b.at;
	put32(e, 0xFFFFFFC0u);
	put32(e + 4, 5168 - 5000);
	put32(e + 8, sizeof(rec));
	put32(e + 12, 0);
	memcpy(flash, rec, 1024);
	memcpy(e - 32, rec + 1024 + 4, 16);
	memcpy(e - 64 + 12, rec + 1024, 4);
	CHECK_INT(eefull_read(flash, REGION, 5168, buf, sizeof(buf), &len, &version), 0);
	CHECK_INT(version, 2);
	CHECK_INT(len, sizeof(rec) - 1);
	CHECK(memcmp(buf, rec + 1, sizeof(rec) - 1) == 0);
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
	reset_ops();
	CHECK_INT(write_start((uint16_t)(start + 1)), 0);
	/* Partition 1 (5436's) is full; partition 0's next record is at 0x26900, watermark 0x13400:
	 * where the stock E71 writes its next record (fact 6). */
	CHECK_INT(win_rec + win_len - 32, 0x26900);
	CHECK_INT(flash[0x2690C] | flash[0x2690D] << 8 | flash[0x2690E] << 16, 0x13400);
	CHECK_INT(violations, 0);
	CHECK_INT(read_start(), start + 1);
	check_untouched();
}


/* SG entries grow down in 16-byte steps. The lowest entry gives the end of the data.
 * Check the fullest partition that can still fit an entry and the 93 stored bytes. */
static uint32_t sg_field(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void check_sg_append(void) {
	uint32_t best = UINT32_MAX, entry = 0, data = 0;
	for (uint32_t base = 0; base < region; base += 0x20000) {
		uint32_t next = 0x20000, end = 16;
		while (next >= 16 && before[base + next - 16] != 0xFF) {
			next -= 16;
			const uint8_t *r = before + base + next;
			end = sg_field(r + 12) + sg_field(r + 8);
		}
		if (next >= 16 + 93 && end <= next - 16 - 93 && next - end < best) {
			best = next - end;
			entry = base + next - 16;
			data = end;
		}
	}
	CHECK(best != UINT32_MAX);
	CHECK_INT(win[1].off, entry);
	CHECK_INT(win[0].off, (entry & ~0x1FFFFu) + (data & ~1u));
	CHECK_INT(sg_field(flash + win[1].off + 12), data);
}

/* The AFC learning's write (D137, gsm-l1-rf.md fact 49): EEFULL 5439's 16 bytes at +0x34 on each
 * phone's own region (ELKA, or SG on the S75), the rest of the block as stored. The S75's
 * record goes where the stock S75 writes its next one (eefull-write.md fact 15): partition 1, the
 * fullest with room, its entry under the lowest and its data at the data end: entry 0x3EE30, data
 * 0x1E7FD, where the stock's own first write of its boot went in the emulator. */
static void test_fullflash_learning(const char *var, uint32_t at, uint32_t size) {
	const char *path = getenv(var);
	uint8_t old[0x5C], now[0x5C], sums[16], version;
	uint32_t len;
	int op_err = 0;

	if (!path || !*path) {
		printf("test_eefull_write: %s not set, its 5439 check skipped\n", var);
		return;
	}
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL);
	if (!f)
		return;
	memset(flash, 0xFF, sizeof(flash));
	CHECK_INT(fseek(f, (long)at, SEEK_SET), 0);
	CHECK_INT(fread(flash, 1, size, f), size);
	fclose(f);
	region = size;
	sg = size == 2 * 0x20000u;
	memcpy(before, flash, sizeof(flash));
	CHECK_INT(eefull_read(flash, size, 5439, old, sizeof(old), &len, &version), 0);
	CHECK_INT(len, sizeof(old));
	CHECK_INT(version, 1);
	for (unsigned i = 0; i < sizeof(sums); i++)
		sums[i] = (uint8_t)(old[0x34 + i] + 1 + i);
	reset_ops();
	CHECK_INT(eefull_write(flash, size, 5439, 0x34, sums, sizeof(sums), &ops, &op_err), 0);
	CHECK_INT(violations, 0);
	CHECK_INT(eefull_read(flash, size, 5439, now, sizeof(now), &len, &version), 0);
	CHECK(memcmp(now, old, 0x34) == 0);
	CHECK(memcmp(now + 0x34, sums, sizeof(sums)) == 0);
	CHECK(memcmp(now + 0x44, old + 0x44, sizeof(old) - 0x44) == 0);
	check_untouched();
	if (sg) {
		/* The stock S75's order (fact 17): FC, entry, F0, data in 64-byte pieces, C0, 00. */
		CHECK(strncmp(order, "ADW", 3) == 0 && strcmp(order + strlen(order) - 2, "VO") == 0);
		check_sg_append();
		/* Again: the next copy goes right below it, its data right after. */
		uint32_t entry = win[1].off, data_end = win[0].off + win[0].len;
		for (unsigned i = 0; i < sizeof(sums); i++)
			sums[i]++;
		reset_ops();
		CHECK_INT(eefull_write(flash, size, 5439, 0x34, sums, sizeof(sums), &ops, &op_err), 0);
		CHECK_INT(win[1].off, entry - 16);
		CHECK_INT(win[2].off, entry);
		CHECK(win[0].off == data_end || win[0].off == data_end - 2);
		CHECK_INT(violations, 0);
	}
	sg = false;
	region = REGION;
}

/* The S66 (SGOLD, the SG layout too) has no 5439, and FW89 writes nothing there (no telephony on
 * the S66; its 5436 is another 561-byte block): the write finds no block and opens nothing. */
static void test_fullflash_s66(void) {
	const char *path = getenv("FW89_FULLFLASH_S66");
	uint8_t sums[16] = {0};
	int op_err = 0;

	if (!path || !*path) {
		printf("test_eefull_write: FW89_FULLFLASH_S66 not set, its check skipped\n");
		return;
	}
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL);
	if (!f)
		return;
	CHECK_INT(fseek(f, 0x220000, SEEK_SET), 0);
	CHECK_INT(fread(flash, 1, 0x40000, f), 0x40000);
	fclose(f);
	reset_ops();
	CHECK_INT(eefull_write(flash, 0x40000, 5439, 0x34, sums, sizeof(sums), &ops, &op_err), -ENOENT);
	CHECK_INT(opens, 0);
}

int main(void) {
	test_fullest_partition();
	test_same_partition();
	test_other_partition();
	test_failure();
	test_refusals();
	test_external_read();
	test_fullflash();
	test_fullflash_learning("FW89_FULLFLASH_EL71", 0x3F40000, REGION);
	test_fullflash_learning("FW89_FULLFLASH_E71", 0x3F40000, REGION);
	test_fullflash_learning("FW89_FULLFLASH_S68", 0x3F40000, REGION);
	test_fullflash_learning("FW89_FULLFLASH_S75", 0x3FA0000, 0x40000);
	test_fullflash_s66();
	return check_result("test_eefull_write");
}
