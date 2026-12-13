/* SPDX-License-Identifier: MIT */
/*
 * CID, CSD and TRAN_SPEED decoding: SD Physical Layer Simplified Specification 5.2, 5.3; MMC
 * (JEDEC JESD84) CID, CSD and EXT_CSD.
 */
#include <errno.h>
#include <stdint.h>

#include <platform/sd.h>

uint32_t sd_bits(const uint32_t r[4], unsigned int lsb, unsigned int width) {
	uint32_t v = 0;

	for (unsigned int b = lsb + width; b-- > lsb;)
		v = (v << 1) | ((r[3 - b / 32] >> (b % 32)) & 1u);
	return v;
}

static char cid_char(uint32_t c) {
	return c >= 0x20 && c < 0x7F ? (char)c : '?';
}

void sd_parse_cid(const uint32_t r[4], struct sd_cid *cid) {
	cid->mid = (uint8_t)sd_bits(r, 120, 8);
	cid->oid[0] = cid_char(sd_bits(r, 112, 8));
	cid->oid[1] = cid_char(sd_bits(r, 104, 8));
	cid->oid[2] = 0;
	for (unsigned int i = 0; i < 5; i++)
		cid->pnm[i] = cid_char(sd_bits(r, 96 - 8 * i, 8));
	cid->pnm[5] = 0;
	cid->prv = (uint8_t)sd_bits(r, 56, 8);
	cid->psn = sd_bits(r, 24, 32);
	cid->year = (uint16_t)(2000 + sd_bits(r, 12, 8));
	cid->month = (uint8_t)sd_bits(r, 8, 4);
}

/* Units 100 kbit/s .. 100 Mbit/s, in tenths so that the multiplier stays an integer. */
static uint32_t tran_speed(uint8_t code, const uint8_t mult[16]) {
	static const uint32_t unit[4] = {10000, 100000, 1000000, 10000000};

	if ((code & 7u) > 3u)
		return 0;
	return unit[code & 3u] * mult[(code >> 3) & 15u];
}

uint32_t sd_tran_speed_hz(uint8_t code) {
	static const uint8_t mult[16] = {0, 10, 12, 13, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 70, 80};

	return tran_speed(code, mult);
}

uint32_t mmc_tran_speed_hz(uint8_t code) {
	static const uint8_t mult[16] = {0, 10, 12, 13, 15, 20, 26, 30, 35, 40, 45, 52, 55, 60, 70, 80};

	return tran_speed(code, mult);
}

/* The CSD fields SD 1.0 and every MMC structure share. */
static void csd_common(const uint32_t r[4], struct sd_csd *csd) {
	csd->structure = (uint8_t)sd_bits(r, 126, 2);
	csd->ccc = (uint16_t)sd_bits(r, 84, 12);
	csd->write_protected = sd_bits(r, 13, 1) || sd_bits(r, 12, 1);
}

/* C_SIZE, C_SIZE_MULT and READ_BL_LEN, laid out alike in SD 1.0 and MMC. */
static int csd_c_size_blocks(const uint32_t r[4], uint32_t *blocks) {
	uint32_t read_bl_len = sd_bits(r, 80, 4);

	if (read_bl_len < 9 || read_bl_len > 11)
		return -EMEDIUMTYPE;
	uint32_t mult_log2 = sd_bits(r, 47, 3) + 2u;
	*blocks = (sd_bits(r, 62, 12) + 1u) << (mult_log2 + read_bl_len - 9u);
	return 0;
}

int sd_parse_csd(const uint32_t r[4], struct sd_csd *csd) {
	csd_common(r, csd);
	csd->spec_vers = 0;
	csd->tran_speed = sd_tran_speed_hz((uint8_t)sd_bits(r, 96, 8));

	if (csd->structure == 0) {
		return csd_c_size_blocks(r, &csd->blocks);
	} else if (csd->structure == 1) {
		uint32_t units = sd_bits(r, 48, 22) + 1u;
		if (units > UINT32_MAX / 1024u)
			return -EMEDIUMTYPE;
		csd->blocks = units * 1024u;
	} else {
		return -EMEDIUMTYPE;
	}
	return 0;
}

void mmc_parse_cid(const uint32_t r[4], struct sd_cid *cid) {
	static const char hex[] = "0123456789ABCDEF";
	uint32_t oid = sd_bits(r, 104, 8);

	cid->mid = (uint8_t)sd_bits(r, 120, 8);
	cid->oid[0] = hex[oid >> 4];
	cid->oid[1] = hex[oid & 15u];
	cid->oid[2] = 0;
	for (unsigned int i = 0; i < 6; i++)
		cid->pnm[i] = cid_char(sd_bits(r, 96 - 8 * i, 8));
	cid->pnm[6] = 0;
	cid->prv = (uint8_t)sd_bits(r, 48, 8);
	cid->psn = sd_bits(r, 16, 32);
	cid->month = (uint8_t)sd_bits(r, 12, 4);
	cid->year = (uint16_t)(1997 + sd_bits(r, 8, 4));
}

int mmc_parse_csd(const uint32_t r[4], struct sd_csd *csd) {
	csd_common(r, csd);
	csd->spec_vers = (uint8_t)sd_bits(r, 122, 4);
	csd->tran_speed = mmc_tran_speed_hz((uint8_t)sd_bits(r, 96, 8));
	return csd_c_size_blocks(r, &csd->blocks);
}

uint32_t mmc_ext_csd_blocks(const uint8_t ext_csd[512]) {
	const uint8_t *p = ext_csd + MMC_EXT_CSD_SEC_COUNT;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

const char *sd_type_name(const struct sd_info *info) {
	if (info->mmc)
		return info->high_capacity ? "mmchc" : "mmc";
	return info->high_capacity ? "sdhc" : "sdsc";
}
