// SPDX-License-Identifier: MIT
/*
 * platform/flashmap on the host, once per board (boardgen's board.h and board.c): the data
 * geometry, erases made of the right physical blocks, programs, and the refusal of every
 * address outside the data region (the apps region of D43 included).
 */
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <platform/flashmap.h>

#include "fake_cfi.h"

static int failures;

#define CHECK(cond, ...)                                \
	do {                                                \
		if (!(cond)) {                                  \
			failures++;                                 \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);                        \
			printf("\n");                               \
		}                                               \
	} while (0)

/* Returns the panic message, or NULL if flashmap_check accepted the range. */
static const char *check(uint32_t addr, uint32_t len) {
	if (setjmp(fake_panic_jmp))
		return fake_panic_msg;
	flashmap_check(addr, len);
	return NULL;
}

static void test_refusals(void) {
	const uint32_t start = fw89_board()->data_start, end = start + fw89_board()->data_size;

	CHECK(!check(start, 2), "the first data word is writable");
	CHECK(!check(end - fw89_board()->flash_block, fw89_board()->flash_block), "the last data block is writable");
	for (unsigned i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "data") == 0)
			continue;
		const char *msg = check(r->start, 2);
		CHECK(msg && strstr(msg, r->name), "region %s at %08x refused by name (%s)", r->name,
		        r->start, msg ? msg : "accepted");
		msg = check(r->start + r->size - 2, 2);
		CHECK(msg != NULL, "end of region %s refused", r->name);
	}
	CHECK(check(start - 2, 4) != NULL, "a range starting below the data region is refused");
	CHECK(check(end - 2, 4) != NULL, "a range ending above the data region is refused");
	CHECK(check(start, 0) != NULL, "an empty range is refused");
	CHECK(check(0xFFFFFFFEu, 4) != NULL, "a wrapping range is refused");
	const char *msg = check(FW89_FLASH_FW_START + 0x100, 2);
	CHECK(msg && strstr(msg, "fw"), "a write into the firmware names fw: %s", msg ? msg : "-");

	/* fw89 flash-refuse: every region but data tried, every one refused, nothing programmed. */
	struct flashmap_refusal r[32];
	unsigned programs = fake_programs, n = flashmap_refusals(r, 32);
	CHECK(n == fw89_board()->region_count - 1u, "flash-refuse tries %u regions", n);
	for (unsigned i = 0; i < n; i++)
		CHECK(r[i].err == FLASHMAP_ERR_REFUSED, "flash-refuse at %08x: %d", r[i].addr, r[i].err);
	CHECK(fake_programs == programs, "flash-refuse programmed");
}

static const uint32_t apps[FW89_FLASH_APPS_COUNT][2] = FW89_FLASH_APPS_SPANS;

static void test_geometry(void) {
	const struct flashmap_data *d = flashmap_data();

	CHECK(d->start == fw89_board()->data_start, "start %08x", d->start);
	CHECK(d->block == fw89_board()->flash_block, "block %x", d->block);
	CHECK(d->blocks == fw89_board()->data_size / fw89_board()->flash_block, "blocks %u", d->blocks);
#if FW89_IMAGE_HAS_EL71
	CHECK(d->blocks == 157 && d->buffer == 1024, "EL71: 157 blocks, buffer %u", d->buffer);
	/* Two apps ranges until the image fits 7.5 MiB (D114, option a). */
	CHECK(FW89_FLASH_APPS_COUNT == 2, "two apps regions, not %d", FW89_FLASH_APPS_COUNT);
	CHECK(apps[FW89_FLASH_APPS_COUNT - 1][1] == 8u << 20, "apps: 8 MiB");
	CHECK(apps[FW89_FLASH_APPS_COUNT - 1][0] + apps[FW89_FLASH_APPS_COUNT - 1][1] == d->start,
	        "apps ends where data starts");
	/* Flash map 5: no stock or crashlog region between them, one run (D136). */
	CHECK(apps[0][0] + apps[0][1] == apps[1][0], "apps_low ends where apps starts");
#else
#if FW89_IMAGE_HAS_S68
	CHECK(d->blocks == 189 && d->buffer == 1024, "S68: 189 blocks, buffer %u", d->buffer);
#else
	CHECK(d->blocks == 381 && d->buffer == 64, "s75: 381 blocks, buffer %u", d->buffer);
#endif
	/* Flash map 4: one apps area; its second range is /data's (D114). */
	CHECK(FW89_FLASH_APPS_COUNT == 1, "one apps region, not %d", FW89_FLASH_APPS_COUNT);
	CHECK(d->start == 0xA1000000u, "data from A1000000, not %08x", d->start);
	CHECK(apps[0][0] + apps[0][1] == d->start, "apps_low ends where data starts (map 5)");
#endif
	CHECK(apps[0][0] == FW89_FLASH_FW_START + FW89_FLASH_FW_SIZE && apps[0][1] == 0x800000u,
	        "apps_low: the 8 MiB after fw, not %x at %08x", apps[0][1], apps[0][0]);
}

static void header(uint8_t *h, const char *name) {
	memset(h, 0, 8);
	memcpy(h, name, strlen(name));
	h[12] = 0xf0;
}

#if !FW89_IMAGE_HAS_EL71
/* An FW89 disk from flash map 3 on a map 4 phone: FFS_0 from 8 MiB on, the old apps area before
 * it. flashmap_grown_head() takes it; anything of a volume in the head, or a tail that isn't
 * FFS_0, it leaves alone. After the head is erased the disk is FW89's single layout. */
static void test_grown(void) {
	const struct flashmap_data *d = flashmap_data();
	const uint32_t head = 8u << 20;
	uint8_t *data = fake_flash + (d->start - FW89_FLASH_BASE);
	uint32_t hdr = FW89_IMAGE_HAS_S75 ? 0 : d->block - 32;
	memset(data, 0xff, d->size);
	CHECK(!flashmap_grown_head(head), "erased: nothing to grow");
	for (uint32_t off = head; off < d->size; off += d->block)
		header(data + off + hdr, "FFS_0");
	/* A head block whose header is blank but not its body is on its way: sieffs erases it. */
	memset(data + 0x4000, 0x12, 0x100);
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "a head block with a blank header");
	memset(data + head - d->block + hdr, 0x34, 16);
	CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "the old disk with code before it");
	CHECK(flashmap_grown_head(head), "the old disk grows");
	CHECK(!flashmap_grown_head(head + d->block), "only from where it started");
	header(data + d->block + hdr, "FFS_1");
	CHECK(!flashmap_grown_head(head), "a volume's label in the head");
	memset(data + d->block + hdr, 0xff, 16);
	header(data + head + d->block + hdr, "FFS_1");
	CHECK(!flashmap_grown_head(head), "a tail that isn't all FFS_0");
	header(data + head + d->block + hdr, "FFS_0");
	data[head + 2 * d->block + hdr + 12] = 0xfc;
	CHECK(flashmap_grown_head(head), "a block of the tail on its way");
	for (uint32_t off = 0; off < head; off += d->block)
		if (!flashmap_block_erased(off))
			memset(data + off, 0xff, d->block);
	CHECK(flashmap_block_erased(head - d->block), "the head erased");
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "then FW89's disk, the head on its way");
	memset(data, 0xff, d->size);
}
#endif

static void test_layout(void) {
	const struct flashmap_data *d = flashmap_data();
	const struct fw89_board *b = fw89_board();
	uint8_t *data = fake_flash + (d->start - FW89_FLASH_BASE);
	uint8_t *first = data + (FW89_IMAGE_HAS_S75 ? 0 : d->block - 32);
	CHECK(flashmap_identify() == FLASHMAP_ERASED, "completely erased");
	data[d->size - 1] = 0;
	CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "data without headers");
	data[d->size - 1] = 0xff;
	for (unsigned i = 0; i < b->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
		for (uint32_t off = 0; off < v->size; off += d->block)
			header(first + (v->start - d->start) + off, v->name);
		if (i + 1 < b->stock_ffs_count)
			CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "incomplete stock");
	}
	CHECK(flashmap_identify() == FLASHMAP_STOCK, "three stock volumes");
	for (unsigned i = 0; i < b->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
		uint8_t *h = first + (v->start - d->start), *h2 = h + d->block, saved[16];
		/* What a cut of power leaves of one block, which sieffs's mount finishes (st_scan). */
		h[12] = 0xc0;
		CHECK(flashmap_identify() == FLASHMAP_STOCK, "%s: a reclaim cut", v->name);
		h[12] = 0xfc;
		CHECK(flashmap_identify() == FLASHMAP_STOCK, "%s: a block's format cut", v->name);
		memcpy(saved, h, 16);
		memset(h, 0xff, 16);
		CHECK(flashmap_identify() == FLASHMAP_STOCK, "%s: the spare block blank", v->name);
		/* An erase the power cut: no header, single 0 bits left in the body (a field dump). */
		uint8_t *body = data + (v->start - d->start) + 0x1000;
		body[0] = 0xfe;
		body[0x11bf0] = 0x7f;
		CHECK(flashmap_identify() == FLASHMAP_STOCK, "%s: a block half erased", v->name);
		body[0] = body[0x11bf0] = 0xff;
		/* Two such blocks, and then many: sieffs's mount formats every one (owner, 2026-12-18). */
		h2[12] = 0xfc;
		CHECK(flashmap_identify() == FLASHMAP_STOCK, "%s: two cut blocks", v->name);
		h2[12] = 0xf0;
		uint32_t blocks = v->size / d->block;
		uint8_t *vh = first + (v->start - d->start);
		for (uint32_t k = 0; k + 1 < blocks; k++) {
			uint8_t *hk = vh + k * d->block;
			if (k % 3 == 0)
				memset(hk, 0xff, 16);           /* blank */
			else if (k % 3 == 1)
				hk[12] = 0xfc;                  /* a format cut */
			else
				memset(hk + 8, 0xff, 8);        /* the label, no state */
		}
		CHECK(flashmap_identify() == FLASHMAP_STOCK,
		        "%s: a format cut across all but the last of %u blocks", v->name, blocks);
		CHECK(!flashmap_identify_verdict()->volume, "%s: no verdict", v->name);
		/* The last labelled block blank too: no block of the volume's left. */
		memset(vh + (blocks - 1) * d->block, 0xff, 16);
		CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "%s: no labelled block", v->name);
		CHECK(flashmap_identify_verdict()->addr == v->start &&
		              !strcmp(flashmap_identify_verdict()->check, "no block with its label"),
		        "%s: verdict %s at %08x", v->name, flashmap_identify_verdict()->check,
		        flashmap_identify_verdict()->addr);
		for (uint32_t k = 0; k < blocks; k++)
			header(vh + k * d->block, v->name);
		/* A wrong label among cut blocks stays unknown. */
		h2[12] = 0xfc;
		header(vh + (blocks - 1) * d->block, "FFS_9");
		CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "%s: another label among cut blocks",
		        v->name);
		CHECK(!strcmp(flashmap_identify_verdict()->check, "another label"), "%s: verdict %s",
		        v->name, flashmap_identify_verdict()->check);
		header(vh + (blocks - 1) * d->block, v->name);
		h2[12] = 0xf0;
		memcpy(h, saved, 16);
		h[12] = 0xf0;
		h[0] ^= 1;
		CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "%s: damaged stock label", v->name);
		CHECK(!strcmp(flashmap_identify_verdict()->check, "another label"), "%s: verdict %s",
		        v->name, flashmap_identify_verdict()->check);
		h[0] ^= 1;
		uint8_t label = h[0];
		h[0] &= (uint8_t)(label - 1);   /* a bit of the volume's label cleared */
		h[12] = 0xff;
		CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "%s: unfinished other label", v->name);
		h[12] = 0xf0;
		h[0] = label;
	}
	CHECK(flashmap_identify() == FLASHMAP_STOCK, "three stock volumes again");
	for (uint32_t off = 0; off < d->size; off += d->block)
		header(first + off, "FFS_0");
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 data image");
	first[12] = 0xc0;
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 interrupted reclaim");
	first[12] = 0xfc;
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 block format cut");
	memset(first, 0xff, 16);
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 spare block blank");
	memset(first + d->block, 0xff, 16);
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 two blocks blank");
	for (uint32_t off = 0; off + d->block < d->size; off += d->block)
		memset(first + off, 0xff, 16);
	CHECK(flashmap_identify() == FLASHMAP_SINGLE, "FW89 format cut, the last block labelled");
	memset(first + d->size - d->block, 0xff, 16);
	CHECK(flashmap_identify() == FLASHMAP_ERASED, "FW89 no labelled block left: blank");
	for (uint32_t off = 0; off < d->size; off += d->block)
		header(first + off, "FFS_0");
	first[d->block] = 'X';
	CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "FW89 another label among FFS_0");
	header(first, "FFS_0");
	header(first + d->block, "FFS_0");
	header(first, "FFS");
	CHECK(flashmap_identify() == FLASHMAP_UNKNOWN, "mixed labels");
	for (uint32_t off = 0; off < d->size; off += d->block)
		header(first + off, "FFS");
	CHECK(flashmap_identify() == FLASHMAP_LEGACY_FFS, "legacy FFS disk");
	CHECK(!fake_erases && !fake_programs, "layout detection cannot modify flash");
}

static void test_erase_program(void) {
	const struct flashmap_data *d = flashmap_data();
	uint8_t buf[512], back[512];

	for (unsigned i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i ^ 0x5A);
	memset(fake_flash + (d->start - FW89_FLASH_BASE), 0, d->size);
	for (unsigned a = 0; a < FW89_FLASH_APPS_COUNT; a++)
		memset(fake_flash + (apps[a][0] - FW89_FLASH_BASE), 0xA5, apps[a][1]);

	unsigned total = 0;
	for (uint32_t b = 0; b < d->blocks; b++) {
		unsigned before = fake_erases;
		int err = flashmap_erase(b * d->block);
		CHECK(err == 0, "erase of block %u: %d", b, err);
		uint32_t addr = d->start + b * d->block;
		unsigned expect = 1;
#if FW89_IMAGE_HAS_S75
		if (addr == 0xA1FE0000u || addr == 0xA2000000u)
			expect = 4;
#endif
		CHECK(fake_erases - before == expect, "block %08x: %u erases, expected %u", addr,
		        fake_erases - before, expect);
		total += fake_erases - before;
		CHECK(fake_unlocked_now == 0, "block %08x left unlocked", addr);
	}
	bool blank = true;
	for (uint32_t i = 0; i < d->size; i++)
		blank &= fake_flash[d->start - FW89_FLASH_BASE + i] == 0xFF;
	CHECK(blank, "the whole data region is erased");
	bool apps_kept = true;
	for (unsigned a = 0; a < FW89_FLASH_APPS_COUNT; a++)
		for (uint32_t i = 0; i < apps[a][1]; i++)
			apps_kept &= fake_flash[apps[a][0] - FW89_FLASH_BASE + i] == 0xA5;
	CHECK(apps_kept, "erasing every data block leaves the apps regions alone");
	printf("%u data blocks, %u physical erases\n", d->blocks, total);

	CHECK(flashmap_program(d->block - 256, buf, 256) == 0, "program at a block's end");
	CHECK(flashmap_read(d->block - 256, back, 256) == 0 && memcmp(buf, back, 256) == 0,
	        "program reads back");
	CHECK(fake_unlocked_now == 0, "program leaves the block locked");
	CHECK(flashmap_program(d->block - 256, buf, 512) == HAL_CFI_ERR_PARAM,
	        "a program across data blocks is refused");
	CHECK(flashmap_program(1, buf, 2) == HAL_CFI_ERR_PARAM, "an odd offset is refused");
	CHECK(flashmap_program(d->size - 2, buf, 4) == HAL_CFI_ERR_PARAM, "past the end is refused");
	CHECK(flashmap_erase(d->block / 2) == HAL_CFI_ERR_PARAM, "an unaligned erase is refused");
	CHECK(flashmap_erase(d->size) == HAL_CFI_ERR_PARAM, "an erase past the end is refused");
	CHECK(flashmap_read(d->size - 2, back, 4) == HAL_CFI_ERR_PARAM, "a read past the end fails");
#if FW89_IMAGE_HAS_S75
	/* A program into the parameter blocks at the chip boundary. */
	uint32_t off = 0xA1FF8000u - d->start - 16;
	CHECK(flashmap_program(off, buf, 32) == 0, "program across two parameter blocks");
	CHECK(flashmap_read(off, back, 32) == 0 && memcmp(buf, back, 32) == 0, "reads back");
#endif
}

/* The EL71's chip checks a block blank (0xBC); the S75's Intel chips have no such command. Run
 * after test_erase_program(): every block erased, the first one programmed at its end. */
static void test_blank_check(void) {
	const struct flashmap_data *d = flashmap_data();
#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S68
	CHECK(flashmap_blank_check(d->block) == 1, "an erased block is blank");
	CHECK(flashmap_blank_check(0) == 0, "a programmed block is not");
	fake_weak_block = d->start + 2 * d->block;
	CHECK(flashmap_blank_check(2 * d->block) == 0, "an erase cut late reads FF but is not blank");
	fake_weak_block = 0;
	CHECK(fake_unlocked_now == 0, "a blank check unlocks nothing");
#else
	CHECK(flashmap_blank_check(d->block) == HAL_CFI_ERR_PARAM, "no blank check: %d",
	        flashmap_blank_check(d->block));
#endif
	CHECK(flashmap_blank_check(d->block / 2) == HAL_CFI_ERR_PARAM, "an unaligned check is refused");
	CHECK(flashmap_blank_check(d->size) == HAL_CFI_ERR_PARAM, "a check past the end is refused");
}

/* A chip FW89 can't drive: the region reads, every program and erase fails, nothing is sent. */
static void test_readonly(void) {
	uint8_t buf[16], back[16];
	unsigned erases = fake_erases, programs = fake_programs;

	memset(buf, 0x5A, sizeof(buf));
	CHECK(flashmap_init_readonly() == 0, "flashmap_init_readonly");
	const struct flashmap_data *d = flashmap_data();
	CHECK(d->blocks == fw89_board()->data_size / fw89_board()->flash_block, "read-only geometry");
	CHECK(flashmap_read(0, back, sizeof(back)) == 0, "read-only: reads");
	CHECK(flashmap_program(0, buf, sizeof(buf)) != 0, "read-only: program fails");
	CHECK(flashmap_erase(0) != 0, "read-only: erase fails");
	CHECK(fake_erases == erases && fake_programs == programs, "read-only: no command sent");
}

static int holds;

static void hold(bool on) {
	holds += on ? 1 : -1;
}

/* The one write into a kept region (D130 amended 2026-12-18): EEFULL through the EEPROM window,
 * exactly the ranges opened, under the hold; nothing after the window closes. */
static void test_eeprom(void) {
	const struct fw89_board_region *ee = NULL;
	for (unsigned i = 0; i < fw89_board()->region_count; i++)
		if (!strcmp(fw89_board()->regions[i].name, "EEFULL"))
			ee = &fw89_board()->regions[i];
	if (!ee)
		return;
	uint32_t rec = ee->start + 0x100, state = ee->start + ee->size - 0x1000;
	const uint8_t zero[16] = {0};
	const struct hal_cfi_chip *c = flashmap_chip(ee->start);

	CHECK(flashmap_eeprom_hold(true) == FLASHMAP_ERR_REFUSED, "a hold without the hook");
	flashmap_set_hold(hold);
	CHECK(flashmap_eeprom_hold(true) == 0 && holds == 1, "hold");
	const struct flashmap_range outside[] = {{fw89_board()->data_start, 0x60}, {state, 2}},
	                            odd[] = {{rec + 1, 0x10}, {state, 2}}, win[] = {{rec, 0x60}, {state, 2}};
	CHECK(flashmap_eeprom_open(outside, 2) == HAL_CFI_ERR_PARAM, "a record outside EEFULL");
	CHECK(flashmap_eeprom_open(odd, 2) == HAL_CFI_ERR_PARAM, "an odd range");
	CHECK(flashmap_eeprom_open(win, HAL_CFI_EEPROM_RANGES + 1) == HAL_CFI_ERR_PARAM, "too many");
	CHECK(flashmap_eeprom_open(win, 2) == 0, "open");
	CHECK(fake_unlocked_now == 2, "both blocks unlocked");
	CHECK(flashmap_eeprom_program(rec + 0x50, zero, 16) == 0, "a program in the record");
	CHECK(fake_flash[rec + 0x50 - FW89_FLASH_BASE] == 0, "programmed");
	CHECK(flashmap_eeprom_program(rec + 0x58, zero, 16) == HAL_CFI_ERR_REFUSED, "past the record");
	CHECK(flashmap_eeprom_program(rec - 2, zero, 2) == HAL_CFI_ERR_REFUSED, "before the record");
	CHECK(flashmap_eeprom_word(state, 0xFF00) == 0, "the state word");
	CHECK(flashmap_eeprom_word(state + 2, 0xFF00) == HAL_CFI_ERR_REFUSED, "after the state word");
	CHECK(c && hal_cfi_erase(c, ee->start) == HAL_CFI_ERR_REFUSED, "an erase in the window");
	CHECK(flashmap_eeprom_close() == 0 && fake_unlocked_now == 0, "close locks both blocks");
	CHECK(flashmap_eeprom_program(rec, zero, 2) == HAL_CFI_ERR_REFUSED, "closed");
	CHECK(c && hal_cfi_unlock(c, rec) == HAL_CFI_ERR_REFUSED, "no unlock once closed");
	/* The SG form: the data, the entry and the state word. */
	const struct flashmap_range sg[] = {{rec, 0x20}, {rec + 0x400, 16}, {state, 4}};
	CHECK(flashmap_eeprom_open(sg, 3) == 0, "open three ranges");
	CHECK(flashmap_eeprom_program(rec, zero, 16) == 0, "the data");
	CHECK(flashmap_eeprom_program(rec + 0x400, zero, 16) == 0, "the entry");
	CHECK(flashmap_eeprom_program(state, zero, 4) == 0, "the state word");
	CHECK(flashmap_eeprom_program(rec + 0x20, zero, 2) == HAL_CFI_ERR_REFUSED, "between");
	CHECK(flashmap_eeprom_program(state + 4, zero, 2) == HAL_CFI_ERR_REFUSED, "past the state");
	CHECK(flashmap_eeprom_close() == 0 && fake_unlocked_now == 0, "close locks the blocks");
	CHECK(flashmap_eeprom_program(rec + 0x400, zero, 2) == HAL_CFI_ERR_REFUSED, "closed again");
	flashmap_eeprom_hold(false);
	CHECK(holds == 0, "the hold given back");
	memset(fake_flash + (rec - FW89_FLASH_BASE), 0xFF, 0x60);
	memset(fake_flash + (rec + 0x400 - FW89_FLASH_BASE), 0xFF, 16);
	memset(fake_flash + (state - FW89_FLASH_BASE), 0xFF, 4);
}

/* Power-off: once frozen, no erase or program reaches the chip. */
static void test_freeze(void) {
	unsigned erases = fake_erases, programs = fake_programs;
	const uint16_t word = 0x1234;

	CHECK(flashmap_apps_hold(true), "apps block before the freeze");
	CHECK(flashmap_apps_hold(false), "release the apps block");
	CHECK(flashmap_freeze(1000) >= 0, "freeze");
	CHECK(!flashmap_apps_hold(true), "apps block after the freeze");
	CHECK(flashmap_erase(0) == FLASHMAP_ERR_REFUSED, "erase after the freeze");
	CHECK(flashmap_program(0, &word, 2) == FLASHMAP_ERR_REFUSED, "program after the freeze");
	CHECK(fake_erases == erases && fake_programs == programs, "the chip untouched");
}

int main(void) {
	/* A die without read-while-write partitions that holds the code and data: /data refused
	 * (a program there would stop the code's fetches, doc/hw/flash-chips.md). */
	fake_cs0_parts = 0;
	fake_init();
	CHECK(flashmap_init() == HAL_CFI_ERR_PARAM, "data beside the code on a die without partitions");
	fake_cs0_parts = 1;
	fake_init();
	CHECK(flashmap_init() == 0, "flashmap_init");
	/* Intel/ST blocks power up locked, but the driver unlocks each for its operation. */
	CHECK(flashmap_protected(fw89_board()->data_start, fw89_board()->data_size) == 0,
	        "no protected Intel/ST block");
	test_geometry();
	test_refusals();
	test_layout();
#if !FW89_IMAGE_HAS_EL71
	test_grown();
#endif
	test_erase_program();
	test_blank_check();
	test_eeprom();
	test_readonly();
	test_freeze();
	printf("%s: %s\n", FW89_BOARD_NAME_STR, failures ? "FAIL" : "PASS");
	return failures != 0;
}
