/* SPDX-License-Identifier: MIT */
/* The phone's IMEI from the boot's OTP read (platform/imei.h, doc/hw/imei.md). */
#include <hal/boot.h>
#include <platform/imei.h>

static const char *const sources[] = {
        [HAL_BOOT_OTP_NOT_READ] = "none",
        [HAL_BOOT_OTP_INTEL] = "pr1",
        [HAL_BOOT_OTP_AMD] = "secsi",
};

enum platform_imei_status platform_imei(char out[16]) {
	const struct hal_boot_otp *otp = hal_boot_otp();
	enum platform_imei_status st = otp->source == HAL_BOOT_OTP_NOT_READ
	                                       ? PLATFORM_IMEI_NOT_READ
	                                       : platform_imei_decode(otp->bytes, out);

	if (st != PLATFORM_IMEI_OK)
		out[0] = '\0';
	return st;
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
	enum platform_imei_status st = platform_imei(imei);
	const char *src = otp->source <= HAL_BOOT_OTP_AMD ? sources[otp->source] : "?";
	char *p = buf, *end = buf + size - 1;

	p = put(p, end, "imei: ");
	if (st == PLATFORM_IMEI_OK) {
		p = put(p, end, imei);
		p = put(p, end, " (otp ");
	} else {
		p = put(p, end, "unknown (");
		p = put(p, end, platform_imei_why(st));
		p = put(p, end, "; otp ");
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
