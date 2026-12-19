/* SPDX-License-Identifier: MIT */
/*
 * The phone's IMEI, from the OTP of the flash die on CS0 that the boot read
 * (doc/hw/imei.md): 14 BCD digits and the Luhn check digit computed from them. When the OTP gives
 * none, from the stock's encrypted copy in the EEPROM: EELITE block 76, else EEFULL block 5009
 * (doc/hw/imei.md, "The IMEI in the EEPROM").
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

/* ---- The IMEI in the EEPROM (doc/hw/imei.md facts 15-20) ---- */

#define PLATFORM_IMEI_EELITE_BLOCK 76u
#define PLATFORM_IMEI_EEFULL_BLOCK 5009u
#define PLATFORM_IMEI_EEPROM_SIZE  10u

/* The stock's cipher: two tables of 16 nibbles and eight round keys. Stock data: bundled at build
 * time from the fullflash (tools/imei_cipher.py, gen/fw89_imei_cipher.h), never committed. */
struct platform_imei_cipher {
	uint8_t hi[16];  /* the high nibble's table */
	uint8_t lo[16];  /* the low nibble's table */
	uint8_t keys[8]; /* EEFULL 5009 takes 0, 2, 4, 6; EELITE 76 1, 3, 5, 7 */
};

enum platform_imei_eeprom_status {
	PLATFORM_IMEI_EEPROM_OK,
	PLATFORM_IMEI_EEPROM_NO_CIPHER,   /* the image has no cipher (a build without the fullflash) */
	PLATFORM_IMEI_EEPROM_NO_BLOCK,    /* no such block, or no EEPROM region on this phone */
	PLATFORM_IMEI_EEPROM_BAD_BLOCK,   /* not 10 bytes of version 0 */
	PLATFORM_IMEI_EEPROM_CHECKSUM,    /* bytes 8 and 9 of the plain text don't match */
	PLATFORM_IMEI_EEPROM_NOT_BCD,     /* a nibble of the 7 IMEI bytes is not a decimal digit */
	PLATFORM_IMEI_EEPROM_CHECK_DIGIT, /* byte 7's high nibble is not the 14's Luhn digit */
};

/*
 * Block 76 or 5009's 10 bytes, decrypted, as 15 digits and a NUL in out (OK), or why not (out is
 * then ""). Pure: no hardware (host tests).
 */
enum platform_imei_eeprom_status platform_imei_eeprom_decode(const struct platform_imei_cipher *c,
        unsigned block, const uint8_t data[PLATFORM_IMEI_EEPROM_SIZE], char out[16]);
const char *platform_imei_eeprom_why(enum platform_imei_eeprom_status st);

/* Where platform_imei() found the IMEI. */
enum platform_imei_source {
	PLATFORM_IMEI_FROM_NONE,
	PLATFORM_IMEI_FROM_OTP,
	PLATFORM_IMEI_FROM_EELITE, /* block 76 */
	PLATFORM_IMEI_FROM_EEFULL, /* block 5009 */
};

/*
 * The phone's IMEI: 15 digits and a NUL in out, or "" and why the OTP gave none. The OTP as the
 * boot read it first; when it gives none, EELITE 76, then EEFULL 5009 (looked up once, then
 * kept). *from (may be NULL) says which.
 */
enum platform_imei_status platform_imei_from(char out[16], enum platform_imei_source *from);
/* platform_imei_from() without the source: OK whenever an IMEI was found, wherever. */
enum platform_imei_status platform_imei(char out[16]);
/* "otp", "eeprom 76", "eeprom 5009" or "none". */
const char *platform_imei_source_name(enum platform_imei_source from);

/*
 * The boot console's line, without a newline (the banner prints it):
 *   imei: <15 digits> (otp <pr1|secsi>, cfi <command set>)
 *   imei: <15 digits> (eeprom <76|5009>; <why the OTP gave none>; otp <none|pr1|secsi>, cfi
 *         <command set>, <the 8 OTP bytes in hex>)
 *   imei: unknown (<why>; eeprom <why>; otp <none|pr1|secsi>, cfi <command set>, <the 8 OTP
 *         bytes in hex>)
 * 128 bytes hold any.
 */
void platform_imei_line(char *buf, unsigned size);
