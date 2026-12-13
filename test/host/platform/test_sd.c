/* SPDX-License-Identifier: MIT */
/* platform/sd's register decoding: SD CID, CSD 1.0 and 2.0, TRAN_SPEED; MMC CID, CSD, EXT_CSD. */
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

	set(r, 48, 22, 0x3FFFFE);
	CHECK_INT(sd_parse_csd(r, &csd), 0);
	CHECK_INT(csd.blocks, 0xFFFFFC00u);
	set(r, 48, 22, 0x3FFFFF); /* 2^32 sectors cannot fit the block count */
	CHECK_INT(sd_parse_csd(r, &csd), -EMEDIUMTYPE);

	set(r, 126, 2, 2); /* SDUC */
	CHECK_INT(sd_parse_csd(r, &csd), -EMEDIUMTYPE);
}

static void test_mmc(void) {
	/* The emulator's eMMC model (QEMU's sd.c) as FW89 read it: CID AA 01 58 51 45 4D 55 21 21 ...
	 */
	const uint32_t cid_r[4] = {0xAA015851, 0x454D5521, 0x2101DEAD, 0xBEEF2A15};
	struct sd_cid cid;

	mmc_parse_cid(cid_r, &cid);
	CHECK_INT(cid.mid, 0xAA);
	CHECK_STR(cid.oid, "58");
	CHECK_STR(cid.pnm, "QEMU!!");
	CHECK_INT(cid.prv, 0x01);
	CHECK_INT(cid.psn, 0xDEADBEEF);
	CHECK_INT(cid.month, 2);
	CHECK_INT(cid.year, 1997 + 10);

	CHECK_INT(mmc_tran_speed_hz(0x2A), 20000000);
	CHECK_INT(mmc_tran_speed_hz(0x32), 26000000);
	CHECK_INT(mmc_tran_speed_hz(0x5A), 52000000);
	CHECK_INT(mmc_tran_speed_hz(0x12), 12000000); /* the stock's top code (doc/hw/mmci.md 5) */
	CHECK_INT(mmc_tran_speed_hz(0x0F), 0);

	/* A 512 MB RS-MMC: CSD 1.2, MMC 3.x, C_SIZE 4095, C_SIZE_MULT 6, READ_BL_LEN 9. */
	uint32_t r[4] = {0};
	struct sd_csd csd;
	set(r, 126, 2, 2);
	set(r, 122, 4, 3);
	set(r, 96, 8, 0x2A);
	set(r, 84, 12, 0x0F5);
	set(r, 80, 4, 9);
	set(r, 62, 12, 4095);
	set(r, 47, 3, 6);
	CHECK_INT(mmc_parse_csd(r, &csd), 0);
	CHECK_INT(csd.structure, 2);
	CHECK_INT(csd.spec_vers, 3);
	CHECK_INT(csd.blocks, 4096u * 256u);
	CHECK_INT(csd.tran_speed, 20000000);
	CHECK(!csd.write_protected);
	set(r, 13, 1, 1);
	CHECK_INT(mmc_parse_csd(r, &csd), 0);
	CHECK(csd.write_protected);
	/* CSD_STRUCTURE 3 ("in EXT_CSD") parses like the others; SD's parser would refuse it */
	set(r, 126, 2, 3);
	CHECK_INT(mmc_parse_csd(r, &csd), 0);
	CHECK_INT(sd_parse_csd(r, &csd), -EMEDIUMTYPE);
	set(r, 80, 4, 8);
	CHECK_INT(mmc_parse_csd(r, &csd), -EMEDIUMTYPE);

	uint8_t ext[512] = {0};
	ext[MMC_EXT_CSD_SEC_COUNT] = 0x00;
	ext[MMC_EXT_CSD_SEC_COUNT + 1] = 0x00;
	ext[MMC_EXT_CSD_SEC_COUNT + 2] = 0xE9;
	ext[MMC_EXT_CSD_SEC_COUNT + 3] = 0x00; /* 15269888 blocks: an 8 GB card */
	CHECK_INT(mmc_ext_csd_blocks(ext), 15269888);

	struct sd_info info = {0};
	CHECK_STR(sd_type_name(&info), "sdsc");
	info.high_capacity = true;
	CHECK_STR(sd_type_name(&info), "sdhc");
	info.mmc = true;
	CHECK_STR(sd_type_name(&info), "mmchc");
	info.high_capacity = false;
	CHECK_STR(sd_type_name(&info), "mmc");
}

int main(void) {
	test_bits();
	test_cid();
	test_tran_speed();
	test_csd_v1();
	test_csd_v2();
	test_mmc();
	return check_result("sd");
}
