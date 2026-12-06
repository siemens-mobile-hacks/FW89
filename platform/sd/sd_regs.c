/* SPDX-License-Identifier: MIT */
/* CID, CSD and TRAN_SPEED decoding (SD Physical Layer Simplified Specification 5.2, 5.3). */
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

uint32_t sd_tran_speed_hz(uint8_t code) {
	/* Units 100 kbit/s .. 100 Mbit/s, in tenths so that the multiplier stays an integer. */
	static const uint32_t unit[4] = {10000, 100000, 1000000, 10000000};
	static const uint8_t mult[16] = {0, 10, 12, 13, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 70, 80};

	if ((code & 7u) > 3u)
		return 0;
	return unit[code & 3u] * mult[(code >> 3) & 15u];
}

int sd_parse_csd(const uint32_t r[4], struct sd_csd *csd) {
	csd->structure = (uint8_t)sd_bits(r, 126, 2);
	csd->tran_speed = sd_tran_speed_hz((uint8_t)sd_bits(r, 96, 8));
	csd->ccc = (uint16_t)sd_bits(r, 84, 12);
	csd->write_protected = sd_bits(r, 13, 1) || sd_bits(r, 12, 1);

	if (csd->structure == 0) {
		uint32_t read_bl_len = sd_bits(r, 80, 4);
		if (read_bl_len < 9 || read_bl_len > 11)
			return -EMEDIUMTYPE;
		uint32_t mult_log2 = sd_bits(r, 47, 3) + 2u;
		csd->blocks = (sd_bits(r, 62, 12) + 1u) << (mult_log2 + read_bl_len - 9u);
	} else if (csd->structure == 1) {
		csd->blocks = (sd_bits(r, 48, 22) + 1u) * 1024u;
	} else {
		return -EMEDIUMTYPE;
	}
	return 0;
}
