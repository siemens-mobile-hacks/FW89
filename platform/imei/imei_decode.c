/* SPDX-License-Identifier: MIT */
/* The OTP's IMEI bytes as digits (platform/imei.h; doc/hw/imei.md facts 3, 4 and "Validation"). */
#include <platform/imei.h>

char platform_imei_luhn(const char *d) {
	unsigned sum = 0;

	/* 3GPP TS 23.003 6.2.1: every second digit from the left, counting the first as 1, doubled. */
	for (unsigned i = 0; i < PLATFORM_IMEI_DIGITS - 1; i++) {
		unsigned v = (unsigned)(d[i] - '0');
		if (i & 1)
			v = v * 2 > 9 ? v * 2 - 9 : v * 2;
		sum += v;
	}
	return (char)('0' + (10 - sum % 10) % 10);
}

enum platform_imei_status platform_imei_decode(const uint8_t otp[8], char out[16]) {
	char d[16];
	unsigned blank = 0;

	out[0] = '\0';
	for (unsigned i = 0; i < 7; i++) {
		blank += otp[i] == 0xFF;
		uint8_t lo = otp[i] & 0x0F, hi = otp[i] >> 4;
		if (lo > 9 || hi > 9)
			continue;
		d[2 * i] = (char)('0' + lo);
		d[2 * i + 1] = (char)('0' + hi);
	}
	if (blank == 7)
		return PLATFORM_IMEI_BLANK;
	for (unsigned i = 0; i < 7; i++)
		if ((otp[i] & 0x0F) > 9 || otp[i] >> 4 > 9)
			return PLATFORM_IMEI_NOT_BCD;
	d[14] = platform_imei_luhn(d);
	d[15] = '\0';
	if (otp[7] >> 4 == 0xF && (otp[7] & 0x0F) <= 9 && '0' + (otp[7] & 0x0F) != d[14])
		return PLATFORM_IMEI_CHECK_DIGIT;
	for (unsigned i = 0; i < sizeof(d); i++)
		out[i] = d[i];
	return PLATFORM_IMEI_OK;
}

const char *platform_imei_why(enum platform_imei_status st) {
	switch (st) {
		case PLATFORM_IMEI_OK:
			return "ok";
		case PLATFORM_IMEI_NOT_READ:
			return "otp not read";
		case PLATFORM_IMEI_BLANK:
			return "otp blank";
		case PLATFORM_IMEI_NOT_BCD:
			return "otp not bcd";
		case PLATFORM_IMEI_CHECK_DIGIT:
			return "check digit wrong";
		default:
			return "?";
	}
}

/* ---- The IMEI in the EEPROM (doc/hw/imei.md facts 15-20) ---- */

/* One round on the 10 bytes x with key k: the right half through the nibble tables, the
 * odd bytes complemented and every byte XORed with the key, XORed into the left half; the
 * halves swap. */
static void eeprom_round(const struct platform_imei_cipher *c, uint8_t x[10], uint8_t k) {
	uint8_t left[5];

	for (unsigned i = 0; i < 5; i++) {
		uint8_t b = x[5 + i];
		uint8_t t = (uint8_t)((c->hi[b >> 4] << 4 & 0xF0) | c->lo[b & 0x0F]);
		left[i] = x[i];
		x[i] = b;
		x[5 + i] = (uint8_t)(left[i] ^ (i & 1 ? (uint8_t)~t : t) ^ k);
	}
}

enum platform_imei_eeprom_status platform_imei_eeprom_decode(const struct platform_imei_cipher *c,
        unsigned block, const uint8_t data[PLATFORM_IMEI_EEPROM_SIZE], char out[16]) {
	uint8_t x[PLATFORM_IMEI_EEPROM_SIZE], odd = 0, even = 0;
	unsigned first = block == PLATFORM_IMEI_EELITE_BLOCK ? 1 : 0;
	char d[16];

	out[0] = '\0';
	for (unsigned i = 0; i < sizeof(x); i++)
		x[i] = data[i];
	for (unsigned r = first; r < sizeof(c->keys); r += 2)
		eeprom_round(c, x, c->keys[r]);
	for (unsigned i = 0; i < 8; i++) {
		if (i & 1)
			odd ^= x[i];
		else
			even ^= x[i];
	}
	if (x[8] != (first ? even : odd) || x[9] != (uint8_t)~(odd ^ even))
		return PLATFORM_IMEI_EEPROM_CHECKSUM;
	for (unsigned i = 0; i < 7; i++) {
		if ((x[i] & 0x0F) > 9 || x[i] >> 4 > 9)
			return PLATFORM_IMEI_EEPROM_NOT_BCD;
		d[2 * i] = (char)('0' + (x[i] & 0x0F));
		d[2 * i + 1] = (char)('0' + (x[i] >> 4));
	}
	d[14] = platform_imei_luhn(d);
	d[15] = '\0';
	if (x[7] != (uint8_t)((d[14] - '0') << 4))
		return PLATFORM_IMEI_EEPROM_CHECK_DIGIT;
	for (unsigned i = 0; i < sizeof(d); i++)
		out[i] = d[i];
	return PLATFORM_IMEI_EEPROM_OK;
}

const char *platform_imei_eeprom_why(enum platform_imei_eeprom_status st) {
	switch (st) {
		case PLATFORM_IMEI_EEPROM_OK:
			return "ok";
		case PLATFORM_IMEI_EEPROM_NO_CIPHER:
			return "no cipher";
		case PLATFORM_IMEI_EEPROM_NO_BLOCK:
			return "no block";
		case PLATFORM_IMEI_EEPROM_BAD_BLOCK:
			return "bad block";
		case PLATFORM_IMEI_EEPROM_CHECKSUM:
			return "checksum";
		case PLATFORM_IMEI_EEPROM_NOT_BCD:
			return "not bcd";
		case PLATFORM_IMEI_EEPROM_CHECK_DIGIT:
			return "check digit wrong";
		default:
			return "?";
	}
}
