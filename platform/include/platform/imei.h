/* SPDX-License-Identifier: MIT */
/*
 * The phone's IMEI, from the OTP of the flash die on CS0 that the boot read
 * (doc/hw/imei.md): 14 BCD digits and the Luhn check digit computed from them.
 */
#pragma once

#include <stdint.h>

#define PLATFORM_IMEI_DIGITS 15

enum platform_imei_status {
	PLATFORM_IMEI_OK,
	PLATFORM_IMEI_NOT_READ,    /* no CFI die on CS0, or a command set without an OTP read */
	PLATFORM_IMEI_BLANK,       /* the 7 bytes are all 0xFF: never programmed */
	PLATFORM_IMEI_NOT_BCD,     /* a nibble of the 7 bytes is not a decimal digit */
	PLATFORM_IMEI_CHECK_DIGIT, /* byte 7 is 0xFd and d is not the Luhn digit of the 14 */
};

/* The IMEI test networks get when the phone's is unknown (the stack's old fixed one). */
#define PLATFORM_IMEI_FALLBACK "358900000000890"

/*
 * The 8 OTP bytes as 15 digits and a NUL in out (PLATFORM_IMEI_OK), or why not (out is then "").
 * Pure: no hardware (host tests).
 */
enum platform_imei_status platform_imei_decode(const uint8_t otp[8], char out[16]);

/* The Luhn check digit ('0'-'9') of the 14 digits at d. */
char platform_imei_luhn(const char *d);

/* What a status means, for logs: "ok", "otp blank", "otp not bcd", ... */
const char *platform_imei_why(enum platform_imei_status st);

/* The phone's IMEI as the boot read it: 15 digits and a NUL in out, or "" and why not. */
enum platform_imei_status platform_imei(char out[16]);

/*
 * The boot console's line, without a newline (the banner prints it):
 *   imei: <15 digits> (otp <pr1|secsi>, cfi <command set>)
 *   imei: unknown (<why>; otp <none|pr1|secsi>, cfi <command set>, <the 8 OTP bytes in hex>)
 * 96 bytes hold either.
 */
void platform_imei_line(char *buf, unsigned size);
