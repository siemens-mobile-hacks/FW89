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

int main(void) {
	test_valid();
	test_byte7();
	test_invalid();
	return check_result("test_imei");
}
