/* SPDX-License-Identifier: MIT */
/* The phone's IMEI from the boot's OTP read, else from the EEPROM (platform/imei.h,
 * doc/hw/imei.md). */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <board.h>
#include <hal/boot.h>
#include <platform/imei.h>

#include "../power/eelite.h"

#if __has_include(<fw89_imei_cipher.h>)
#include <fw89_imei_cipher.h>
#endif

static const char *const sources[] = {
        [HAL_BOOT_OTP_NOT_READ] = "none",
        [HAL_BOOT_OTP_INTEL] = "pr1",
        [HAL_BOOT_OTP_AMD] = "secsi",
};

static enum platform_imei_status otp_imei(char out[16]) {
	const struct hal_boot_otp *otp = hal_boot_otp();
	enum platform_imei_status st = otp->source == HAL_BOOT_OTP_NOT_READ
	                                       ? PLATFORM_IMEI_NOT_READ
	                                       : platform_imei_decode(otp->bytes, out);

	if (st != PLATFORM_IMEI_OK)
		out[0] = '\0';
	return st;
}

#ifdef FW89_IMEI_CIPHER_BUILTIN
/* The board's EELITE or EEFULL region; the S65 and S66 have no flash map, their stock keeps
 * both at layout A's places (doc/hw/sgold-flash.md). */
static bool region(const char *name, const uint8_t **p, uint32_t *size) {
	const struct fw89_board *b = fw89_board();

	for (size_t i = 0; b && i < b->region_count; i++) {
		if (strcmp(b->regions[i].name, name) == 0) {
			*p = (const uint8_t *)(uintptr_t)b->regions[i].start;
			*size = b->regions[i].size;
			return true;
		}
	}
	if (fw89_board_is(FW89_PHONE_S66) || fw89_board_is(FW89_PHONE_S65)) {
		bool lite = name[2] == 'L';
		*p = (const uint8_t *)(uintptr_t)(FW89_FLASH_BASE + (lite ? 0xFE0000u : 0x220000u));
		*size = lite ? 0x20000u : 0x40000u;
		return true;
	}
	return false;
}

static enum platform_imei_eeprom_status eeprom_block(unsigned id, char out[16]) {
	uint8_t data[32];
	const uint8_t *p;
	uint32_t size, len = 0;
	uint8_t version = 0xFF;

	out[0] = '\0';
	if (!region(id < 5000 ? "EELITE" : "EEFULL", &p, &size))
		return PLATFORM_IMEI_EEPROM_NO_BLOCK;
	if (id < 5000) {
		struct eelite_block b;
		int ret = eelite_find(p, size, id, &b);
		if (ret == -ENOENT)
			return PLATFORM_IMEI_EEPROM_NO_BLOCK;
		if (ret < 0 || b.size != PLATFORM_IMEI_EEPROM_SIZE)
			return PLATFORM_IMEI_EEPROM_BAD_BLOCK;
		memcpy(data, b.data, b.size);
		len = b.size;
		version = b.version;
	} else {
		int ret = eefull_read(p, size, id, data, sizeof(data), &len, &version);
		if (ret == -ENOENT)
			return PLATFORM_IMEI_EEPROM_NO_BLOCK;
		if (ret < 0)
			return PLATFORM_IMEI_EEPROM_BAD_BLOCK;
	}
	if (len != PLATFORM_IMEI_EEPROM_SIZE || version != 0)
		return PLATFORM_IMEI_EEPROM_BAD_BLOCK;
	return platform_imei_eeprom_decode(&fw89_imei_cipher, id, data, out);
}
#else
static enum platform_imei_eeprom_status eeprom_block(unsigned id, char out[16]) {
	(void)id;
	out[0] = '\0';
	return PLATFORM_IMEI_EEPROM_NO_CIPHER;
}
#endif

/* The EEPROM's answer, looked up at the first call (the boot banner, before any thread). */
static struct {
	bool done;
	enum platform_imei_source from;
	enum platform_imei_eeprom_status why; /* block 76's, then 5009's when both fail */
	char imei[PLATFORM_IMEI_DIGITS + 1];
} eeprom;

static void eeprom_lookup(void) {
	if (eeprom.done)
		return;
	eeprom.done = true;
	eeprom.from = PLATFORM_IMEI_FROM_NONE;
	eeprom.why = eeprom_block(PLATFORM_IMEI_EELITE_BLOCK, eeprom.imei);
	if (eeprom.why == PLATFORM_IMEI_EEPROM_OK) {
		eeprom.from = PLATFORM_IMEI_FROM_EELITE;
		return;
	}
	enum platform_imei_eeprom_status full = eeprom_block(PLATFORM_IMEI_EEFULL_BLOCK, eeprom.imei);
	if (full == PLATFORM_IMEI_EEPROM_OK)
		eeprom.from = PLATFORM_IMEI_FROM_EEFULL;
	else if (eeprom.why == PLATFORM_IMEI_EEPROM_NO_BLOCK)
		eeprom.why = full;
}

enum platform_imei_status platform_imei_from(char out[16], enum platform_imei_source *from) {
	enum platform_imei_status st = otp_imei(out);
	enum platform_imei_source src =
	        st == PLATFORM_IMEI_OK ? PLATFORM_IMEI_FROM_OTP : PLATFORM_IMEI_FROM_NONE;

	if (st != PLATFORM_IMEI_OK) {
		eeprom_lookup();
		if (eeprom.from != PLATFORM_IMEI_FROM_NONE) {
			memcpy(out, eeprom.imei, sizeof(eeprom.imei));
			src = eeprom.from;
			st = PLATFORM_IMEI_OK;
		}
	}
	if (from)
		*from = src;
	return st;
}

enum platform_imei_status platform_imei(char out[16]) {
	return platform_imei_from(out, NULL);
}

const char *platform_imei_source_name(enum platform_imei_source from) {
	switch (from) {
		case PLATFORM_IMEI_FROM_OTP:
			return "otp";
		case PLATFORM_IMEI_FROM_EELITE:
			return "eeprom 76";
		case PLATFORM_IMEI_FROM_EEFULL:
			return "eeprom 5009";
		default:
			return "none";
	}
}

static char *put(char *p, char *end, const char *s) {
	while (*s && p < end)
		*p++ = *s++;
	return p;
}

static char *put_hex(char *p, char *end, unsigned v, unsigned digits) {
	while (digits-- && p < end)
		*p++ = "0123456789abcdef"[(v >> (4 * digits)) & 0xF];
	return p;
}

/* Without printf: the boot banner prints it before the OS runs. */
void platform_imei_line(char *buf, unsigned size) {
	const struct hal_boot_otp *otp = hal_boot_otp();
	char imei[PLATFORM_IMEI_DIGITS + 1];
	enum platform_imei_status st = otp_imei(imei);
	const char *src = otp->source <= HAL_BOOT_OTP_AMD ? sources[otp->source] : "?";
	char *p = buf, *end = buf + size - 1;

	p = put(p, end, "imei: ");
	if (st == PLATFORM_IMEI_OK) {
		p = put(p, end, imei);
		p = put(p, end, " (otp ");
	} else {
		eeprom_lookup();
		if (eeprom.from != PLATFORM_IMEI_FROM_NONE) {
			p = put(p, end, eeprom.imei);
			p = put(p, end, " (");
			p = put(p, end, platform_imei_source_name(eeprom.from));
			p = put(p, end, "; ");
		} else {
			p = put(p, end, "unknown (");
			p = put(p, end, platform_imei_why(st));
			p = put(p, end, "; eeprom ");
			p = put(p, end, platform_imei_eeprom_why(eeprom.why));
			p = put(p, end, "; ");
		}
		if (eeprom.from != PLATFORM_IMEI_FROM_NONE) {
			p = put(p, end, platform_imei_why(st));
			p = put(p, end, "; ");
		}
		p = put(p, end, "otp ");
	}
	p = put(p, end, src);
	p = put(p, end, ", cfi ");
	p = put_hex(p, end, otp->cmdset, 4);
	if (st != PLATFORM_IMEI_OK) {
		p = put(p, end, ", ");
		for (unsigned i = 0; i < sizeof(otp->bytes); i++)
			p = put_hex(p, end, otp->bytes[i], 2);
	}
	p = put(p, end, ")");
	*p = '\0';
}
