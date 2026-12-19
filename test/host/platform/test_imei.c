/* SPDX-License-Identifier: MIT */
/* platform/imei's decoding of the OTP bytes (doc/hw/imei.md), with the emulator's test IMEIs. */
#include <string.h>

#include <platform/imei.h>

#include "../lib/check.h"

/* What pmb887x-emu's --siemens-imei makes of an IMEI: 7 BCD bytes, low nibble first, then 0xFF. */
static void otp_of(const char *imei, uint8_t otp[8]) {
	for (unsigned i = 0; i < 7; i++)
		otp[i] = (uint8_t)((imei[2 * i] - '0') | (imei[2 * i + 1] - '0') << 4);
	otp[7] = 0xFF;
}

static void test_valid(void) {
	static const char *const imeis[] = {"490154203237518", "001010123456780"};
	for (unsigned i = 0; i < sizeof(imeis) / sizeof(imeis[0]); i++) {
		uint8_t otp[8];
		char out[16];
		otp_of(imeis[i], otp);
		CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_OK);
		CHECK_STR(out, imeis[i]);
		CHECK_INT(platform_imei_luhn(imeis[i]), imeis[i][14]);
	}
	/* The emulator's default: the bytes it exports for the stock (PMB887X_FLASH0_OTP1). */
	static const uint8_t emu[8] = {0x94, 0x10, 0x45, 0x02, 0x23, 0x73, 0x15, 0xFF};
	char out[16];
	CHECK_INT(platform_imei_decode(emu, out), PLATFORM_IMEI_OK);
	CHECK_STR(out, "490154203237518");
}

static void test_byte7(void) {
	uint8_t otp[8];
	char out[16];
	otp_of("490154203237518", otp);
	otp[7] = 0xF8; /* the right check digit */
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_OK);
	otp[7] = 0xF7;
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_CHECK_DIGIT);
	CHECK_STR(out, "");
	otp[7] = 0x00; /* not a check digit: ignored, as the stock ignores byte 7 */
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_OK);
	otp[7] = 0xAB;
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_OK);
}

static void test_invalid(void) {
	uint8_t otp[8];
	char out[16] = "x";
	memset(otp, 0xFF, sizeof(otp));
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_BLANK);
	CHECK_STR(out, "");
	otp[7] = 0x00;
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_BLANK);
	otp_of("490154203237518", otp);
	otp[3] = 0x2A;
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_NOT_BCD);
	otp_of("490154203237518", otp);
	otp[6] = 0xF5; /* a partly programmed OTP */
	CHECK_INT(platform_imei_decode(otp, out), PLATFORM_IMEI_NOT_BCD);
	CHECK_STR(platform_imei_why(PLATFORM_IMEI_BLANK), "otp blank");
	CHECK_STR(platform_imei_why(PLATFORM_IMEI_NOT_READ), "otp not read");
}

/* ---- The EEPROM's copy, a made-up cipher (no stock bytes: doc/hw/imei.md facts 15-20) ---- */

static const struct platform_imei_cipher cipher = {
        .hi = {9, 2, 14, 7, 0, 11, 4, 13, 6, 1, 15, 8, 3, 10, 5, 12},
        .lo = {5, 12, 1, 8, 15, 6, 13, 2, 9, 0, 7, 14, 3, 10, 4, 11},
        .keys = {0x3A, 0xC5, 0x71, 0x0E, 0x9B, 0x64, 0xD2, 0x28},
};

static uint8_t round_f(uint8_t b, unsigned i, uint8_t k) {
	uint8_t t = (uint8_t)((cipher.hi[b >> 4] << 4 & 0xF0) | cipher.lo[b & 0x0F]);
	return (uint8_t)((i & 1 ? (uint8_t)~t : t) ^ k);
}

/* The inverse of the stock's decrypt: the rounds undone with the block's keys, last first. */
static void encrypt(unsigned block, const uint8_t plain[10], uint8_t out[10]) {
	unsigned first = block == PLATFORM_IMEI_EELITE_BLOCK ? 1 : 0;
	uint8_t x[10];

	memcpy(x, plain, sizeof(x));
	for (int r = 6 + (int)first; r >= (int)first; r -= 2) {
		uint8_t prev[10];
		for (unsigned i = 0; i < 5; i++) {
			prev[5 + i] = x[i];
			prev[i] = (uint8_t)(x[5 + i] ^ round_f(x[i], i, cipher.keys[r]));
		}
		memcpy(x, prev, sizeof(x));
	}
	memcpy(out, x, sizeof(x));
}

/* The plain text the stock keeps: 7 BCD bytes, the check digit in byte 7's high nibble, then
 * the XOR of the even bytes (76) or the odd ones (5009) and the complement of all eight's. */
static void plain_of(unsigned block, const char *imei, uint8_t p[10]) {
	uint8_t odd = 0, even = 0;
	for (unsigned i = 0; i < 7; i++)
		p[i] = (uint8_t)((imei[2 * i] - '0') | (imei[2 * i + 1] - '0') << 4);
	p[7] = (uint8_t)((imei[14] - '0') << 4);
	for (unsigned i = 0; i < 8; i++) {
		if (i & 1)
			odd ^= p[i];
		else
			even ^= p[i];
	}
	p[8] = block == PLATFORM_IMEI_EELITE_BLOCK ? even : odd;
	p[9] = (uint8_t)~(odd ^ even);
}

static void test_eeprom(void) {
	static const unsigned blocks[] = {PLATFORM_IMEI_EELITE_BLOCK, PLATFORM_IMEI_EEFULL_BLOCK};
	static const char *const imeis[] = {"490154203237518", "001010123456780", "353456789012348"};
	for (unsigned b = 0; b < 2; b++) {
		for (unsigned i = 0; i < 3; i++) {
			uint8_t plain[10], data[10];
			char out[16] = "x";
			CHECK_INT(platform_imei_luhn(imeis[i]), imeis[i][14]);
			plain_of(blocks[b], imeis[i], plain);
			encrypt(blocks[b], plain, data);
			CHECK_INT(platform_imei_eeprom_decode(&cipher, blocks[b], data, out),
			        PLATFORM_IMEI_EEPROM_OK);
			CHECK_STR(out, imeis[i]);
			/* The other block's keys and checksum don't fit. */
			CHECK(platform_imei_eeprom_decode(&cipher, blocks[!b], data, out) !=
			        PLATFORM_IMEI_EEPROM_OK);
			CHECK_STR(out, "");
		}
	}
	uint8_t plain[10], data[10];
	char out[16];
	unsigned lite = PLATFORM_IMEI_EELITE_BLOCK, full = PLATFORM_IMEI_EEFULL_BLOCK;

	plain_of(lite, "490154203237518", plain);
	encrypt(lite, plain, data);
	data[2] ^= 0x01; /* one bit off: the checksums catch it */
	CHECK_INT(platform_imei_eeprom_decode(&cipher, lite, data, out), PLATFORM_IMEI_EEPROM_CHECKSUM);
	plain_of(full, "490154203237518", plain);
	plain[7] = 0x70; /* a wrong check digit, the checksums made over it */
	plain[8] = plain[1] ^ plain[3] ^ plain[5] ^ plain[7];
	plain[9] = (uint8_t)~(
	        plain[0] ^ plain[1] ^ plain[2] ^ plain[3] ^ plain[4] ^ plain[5] ^ plain[6] ^ plain[7]);
	encrypt(full, plain, data);
	CHECK_INT(platform_imei_eeprom_decode(&cipher, full, data, out),
	        PLATFORM_IMEI_EEPROM_CHECK_DIGIT);
	CHECK_STR(out, "");
	plain_of(full, "490154203237518", plain);
	plain[4] = 0xA3;
	plain[8] = plain[1] ^ plain[3] ^ plain[5] ^ plain[7];
	plain[9] = (uint8_t)~(
	        plain[0] ^ plain[1] ^ plain[2] ^ plain[3] ^ plain[4] ^ plain[5] ^ plain[6] ^ plain[7]);
	encrypt(full, plain, data);
	CHECK_INT(platform_imei_eeprom_decode(&cipher, full, data, out), PLATFORM_IMEI_EEPROM_NOT_BCD);
	/* An erased block decrypts to noise. */
	memset(data, 0xFF, sizeof(data));
	CHECK(platform_imei_eeprom_decode(&cipher, lite, data, out) != PLATFORM_IMEI_EEPROM_OK);
	CHECK_STR(platform_imei_eeprom_why(PLATFORM_IMEI_EEPROM_CHECKSUM), "checksum");
}

int main(void) {
	test_valid();
	test_byte7();
	test_invalid();
	test_eeprom();
	return check_result("test_imei");
}
