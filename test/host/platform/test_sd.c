/* SPDX-License-Identifier: MIT */
/* platform/sd's register decoding: CID, CSD versions 1.0 and 2.0, TRAN_SPEED. */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <platform/sd.h>

#include "../lib/check.h"

static void set(uint32_t r[4], unsigned int lsb, unsigned int width, uint32_t v) {
	for (unsigned int i = 0; i < width; i++) {
		unsigned int b = lsb + i;
		uint32_t m = 1u << (b % 32);
		r[3 - b / 32] = (v >> i) & 1u ? r[3 - b / 32] | m : r[3 - b / 32] & ~m;
	}
}

static void test_bits(void) {
	const uint32_t r[4] = {0x12345678, 0x9ABCDEF0, 0x0F1E2D3C, 0x4B5A6978};

	CHECK_INT(sd_bits(r, 120, 8), 0x12);
	CHECK_INT(sd_bits(r, 96, 32), 0x12345678);
	CHECK_INT(sd_bits(r, 0, 8), 0x78);
	CHECK_INT(sd_bits(r, 28, 8), 0xC4); /* across a word boundary */
	CHECK_INT(sd_bits(r, 127, 1), 0);
}

static void test_cid(void) {
	/* The emulator's card (pmb887x-emu, QEMU's sd.c), as the HAL suite read it. */
	const uint32_t r[4] = {0xAA585951, 0x454D5521, 0x01DEADBE, 0xEF006218};
	struct sd_cid cid;

	sd_parse_cid(r, &cid);
	CHECK_INT(cid.mid, 0xAA);
	CHECK_STR(cid.oid, "XY");
	CHECK_STR(cid.pnm, "QEMU!");
	CHECK_INT(cid.prv, 0x01);
	CHECK_INT(cid.psn, 0xDEADBEEF);
	CHECK_INT(cid.year, 2006);
	CHECK_INT(cid.month, 2);

	uint32_t bad[4] = {0};
	set(bad, 112, 8, 0x01);
	set(bad, 96, 8, 0xFF);
	sd_parse_cid(bad, &cid);
	CHECK_INT(cid.oid[0], '?');
	CHECK_INT(cid.pnm[0], '?');
	CHECK_INT(strlen(cid.pnm), 5);
}

static void test_tran_speed(void) {
	CHECK_INT(sd_tran_speed_hz(0x32), 25000000);
	CHECK_INT(sd_tran_speed_hz(0x5A), 50000000);
	CHECK_INT(sd_tran_speed_hz(0x2A), 20000000);
	CHECK_INT(sd_tran_speed_hz(0x0B), 100000000);
	CHECK_INT(sd_tran_speed_hz(0x08), 100000);
	CHECK_INT(sd_tran_speed_hz(0x00), 0);
	CHECK_INT(sd_tran_speed_hz(0x34), 0); /* reserved unit */
}

static void test_csd_v1(void) {
	uint32_t r[4] = {0};
	struct sd_csd csd;

	/* A 128 MiB card as QEMU describes it: 512-byte blocks, C_SIZE_MULT 7, C_SIZE 511. */
	set(r, 126, 2, 0);
	set(r, 96, 8, 0x32);
	set(r, 84, 12, 0x5B5);
	set(r, 80, 4, 9);
	set(r, 62, 12, 511);
	set(r, 47, 3, 7);
	CHECK_INT(sd_parse_csd(r, &csd), 0);
	CHECK_INT(csd.structure, 0);
	CHECK_INT(csd.blocks, 262144);
	CHECK_INT(csd.tran_speed, 25000000);
	CHECK_INT(csd.ccc, 0x5B5);
	CHECK(!csd.write_protected);

	/* 2 GB cards use READ_BL_LEN 10: (4095 + 1) * 512 * 1024 bytes = 2 GiB. */
	set(r, 80, 4, 10);
	set(r, 62, 12, 4095);
	CHECK_INT(sd_parse_csd(r, &csd), 0);
	CHECK_INT(csd.blocks, 4194304);

	set(r, 12, 1, 1);
	CHECK_INT(sd_parse_csd(r, &csd), 0);
	CHECK(csd.write_protected);

	set(r, 80, 4, 12);
	CHECK_INT(sd_parse_csd(r, &csd), -EMEDIUMTYPE);
}

static void test_csd_v2(void) {
	uint32_t r[4] = {0};
	struct sd_csd csd;

	/* An 8 GB SDHC card: C_SIZE 15159 gives 15160 * 512 KiB. */
	set(r, 126, 2, 1);
	set(r, 96, 8, 0x32);
	set(r, 48, 22, 15159);
	CHECK_INT(sd_parse_csd(r, &csd), 0);
	CHECK_INT(csd.structure, 1);
	CHECK_INT(csd.blocks, 15160u * 1024u);

	set(r, 126, 2, 2); /* SDUC */
	CHECK_INT(sd_parse_csd(r, &csd), -EMEDIUMTYPE);
}

int main(void) {
	test_bits();
	test_cid();
	test_tran_speed();
	test_csd_v1();
	test_csd_v2();
	return check_result("sd");
}
