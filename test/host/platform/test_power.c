/* SPDX-License-Identifier: MIT */
/*
 * platform/power's pure parts: the EELITE lookup on built SG and NSG partitions, the calibration
 * block parser and the battery arithmetic. With FW89_FULLFLASH_EL71 / FW89_FULLFLASH_S75 set
 * (read only), also block 67 of the phone's own EELITE region.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <platform/power.h>

#include "../lib/check.h"
#include "eelite.h"

#define BLOCK    0x10000u
#define VALID    0xFFFFFFC0u
#define OBSOLETE 0xFFFFFF00u

static uint8_t part[BLOCK * 4];
static bool flash_held;

bool flashmap_apps_hold(bool on) {
	CHECK(flash_held != on);
	flash_held = on;
	return true;
}

/* A write in the partition's bank is under way whenever nobody holds the flash. */
static const uint8_t *read_part(uint32_t addr) {
	static uint8_t status[sizeof(part)];

	(void)addr;
	if (flash_held)
		return part;
	for (size_t i = 0; i < sizeof(status); i += 2)
		status[i] = 0x80;
	return status;
}

#define DEVICE_ECC_PTR(addr) read_part(addr)
#include "../../../platform/board/device_ecc.c"
#define IDENTITY_PTR(addr) read_part(addr)
static struct fw89_board bluemoon_phone; /* used once it has a controller */

static const struct fw89_board *identity_board(void) {
	return bluemoon_phone.bluetooth ? &bluemoon_phone : fw89_board();
}
#define fw89_board() identity_board()
#include "../../../platform/board/identity.c"
#undef fw89_board

static uint32_t uid;

void hal_board_chip_uid(uint32_t out[3]) {
	out[0] = uid;
	out[1] = out[2] = 0;
}

static void put16(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
	put16(p, v);
	put16(p + 2, v >> 16);
}

static void header(uint8_t *h) {
	memcpy(h, "EELITE\0\0", 8);
	put16(h + 8, 1);
	put16(h + 10, 0);
	put32(h + 12, 0xFFFFFFF0u);
}

/* SG: header at the start, 16-byte entries from the end, data with a trailing version byte. */
static void sg_entry(unsigned int n, uint32_t state, uint32_t id, uint32_t off, const char *data,
        uint8_t version) {
	uint8_t *e = part + BLOCK * 2 - 16 * n;
	uint32_t len = (uint32_t)strlen(data);

	put32(e, state);
	put32(e + 4, id);
	put32(e + 8, len + 1);
	put32(e + 12, off);
	memcpy(part + off, data, len);
	part[off + len] = version;
}

static void test_sg(void) {
	struct eelite_block b;

	memset(part, 0xFF, sizeof(part));
	header(part);
	sg_entry(1, OBSOLETE, 67, 0x100, "old copy", 0);
	sg_entry(2, VALID, 12, 0x200, "other", 0);
	sg_entry(3, VALID, 67, 0x300, "the calibration", 1);
	CHECK_INT(eelite_find(part, BLOCK * 2, 67, &b), 0);
	CHECK_INT(b.size, 15);
	CHECK_INT(b.version, 1);
	CHECK(memcmp(b.data, "the calibration", 15) == 0);
	CHECK_INT(eelite_find(part, BLOCK * 2, 99, &b), -ENOENT);
	put32(part + BLOCK * 2 - 16 * 2, 0x12345678u);
	CHECK_INT(eelite_find(part, BLOCK * 2, 67, &b), -EINVAL);
	memset(part, 0xFF, 16);
	CHECK_INT(eelite_find(part, BLOCK * 2, 67, &b), -ENOENT);
}

/* NSG: header in the last 32 bytes of the 4th block, 32-byte entries below it. */
static uint8_t *nsg_entry(
        unsigned int n, uint32_t state, uint16_t id, uint8_t version, uint16_t size) {
	uint8_t *e = part + BLOCK * 4 - 32 * n - 32;

	put32(e, state);
	put32(e + 4, id | (uint32_t)version << 24);
	put32(e + 8, size);
	return e;
}

static void test_nsg(void) {
	struct eelite_block b;
	char big[40];

	memset(part, 0xFF, sizeof(part));
	header(part + BLOCK * 4 - 32);
	for (unsigned int i = 0; i < sizeof(big); i++)
		big[i] = (char)('a' + i % 26);
	put32(nsg_entry(1, VALID, 67, 0, 20) + 12, 0x1000);
	memcpy(part + 0x1000, "an older valid copy.", 20);
	put32(nsg_entry(2, VALID, 67, 1, sizeof(big)) + 12, 0x2000);
	memcpy(part + 0x2000, big, sizeof(big));
	/* Two valid copies (a cut before the old one went obsolete): the stock's mount keeps the
	 * first it finds and obsoletes the other (sieeeprom doc/format.md M). */
	CHECK_INT(eelite_find(part, BLOCK * 4, 67, &b), 0);
	CHECK_INT(b.size, 20);
	CHECK_INT(b.version, 0);
	CHECK(memcmp(b.data, "an older valid copy.", 20) == 0);
	put32(part + BLOCK * 4 - 64, OBSOLETE);
	CHECK_INT(eelite_find(part, BLOCK * 4, 67, &b), 0);
	CHECK_INT(b.size, sizeof(big));
	CHECK_INT(b.version, 1);
	CHECK(memcmp(b.data, big, sizeof(big)) == 0);

	/* A 5-byte block stored inline: reserved = 16 + 5 below its entry, 32-byte aligned. */
	uint8_t *e = nsg_entry(3, VALID, 7, 2, 5);
	uint32_t at = (uint32_t)(e - part), off = at - 21;
	if (off & 16)
		off += 32 - (off & 31);
	memcpy(part + off, "hello", 5);
	CHECK_INT(eelite_find(part, BLOCK * 4, 7, &b), 0);
	CHECK_INT(b.size, 5);
	CHECK_INT(b.version, 2);
	CHECK(b.data == part + off && memcmp(b.data, "hello", 5) == 0); /* in place: one run */
	/* The partition found from a region that starts with it and runs on past it. */
	CHECK_INT(eelite_find(part, sizeof(part), 7, &b), 0);
}

static void test_device_ecc(void) {
	uint8_t records[4] = {0};
	const char bytes[] = "\x54\xf6\x87\xf9";

	memset(part, 0xff, sizeof(part));
	CHECK(!platform_board_ecc(records));
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "EELITE"))
			continue;
		if (r->size == BLOCK * 2) {
			header(part);
			sg_entry(1, VALID, 0x4a, 0x100, bytes, 1);
			CHECK(!platform_board_ecc(records));
			sg_entry(1, VALID, 0x4a, 0x100, bytes + 1, 0);
			CHECK(!platform_board_ecc(records));
			sg_entry(1, VALID, 0x4a, 0x100, bytes, 0);
		} else {
			CHECK_INT(r->size, BLOCK * 4);
			header(part + BLOCK * 4 - 32);
			nsg_entry(1, VALID, 0x4a, 1, 4);
			CHECK(!platform_board_ecc(records));
			nsg_entry(1, VALID, 0x4a, 0, 3);
			CHECK(!platform_board_ecc(records));
			uint8_t *e = nsg_entry(1, VALID, 0x4a, 0, 4);
			memcpy(e - 20, bytes, 4);
		}
		CHECK(platform_board_ecc(records));
		CHECK(!memcmp(records, bytes, 4));
		return;
	}
	CHECK(false);
}

/* Block 218 with these six bytes. */
static void put_address(const char *bytes) {
	memset(part, 0xff, sizeof(part));
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "EELITE"))
			continue;
		if (r->size == BLOCK * 2) {
			header(part);
			sg_entry(1, VALID, 218, 0x100, bytes, 6);
		} else {
			header(part + BLOCK * 4 - 32);
			memcpy(nsg_entry(1, VALID, 218, 6, 6) - 22, bytes, 6);
		}
	}
}

/* The SGOLD phones' block 218: what their stock gives the BlueMoon, the address backwards in front. */
static void test_bluemoon(void) {
	char data[61];
	struct platform_bluemoon config;
	uint8_t address[6];

	CHECK_INT(platform_bt_bluemoon(&config), -ENODEV);
	bluemoon_phone = (struct fw89_board){.bluetooth = FW89_BT_BLUEMOON, .eelite = 0xA0040000};
	memset(part, 0xff, sizeof(part));
	header(part);
	CHECK_INT(platform_bt_bluemoon(&config), -ENOENT);
	for (int i = 0; i < 60; i++)
		data[i] = (char)(i + 1);
	data[60] = 0;
	sg_entry(1, VALID, 218, 0x100, data, 5);
	uint8_t *b = memmem(part, sizeof(part), data, 60);
	CHECK(b);
	if (!b)
		return;
	b[6] = 0x20;
	b[0x23 + 9] = 0;
	static const struct {
		uint8_t divider;
		unsigned baud;
	} rates[] = {{0x70, 115200}, {0x37, 230400}, {0x1b, 460800}, {0x0d, 0}};
	for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		b[0x23 + 10] = rates[i].divider;
		CHECK_INT(platform_bt_bluemoon(&config), rates[i].baud ? 0 : -EINVAL);
		CHECK_INT(config.baud, rates[i].baud);
	}
	b[0x23 + 10] = 0x1b;
	CHECK_INT(platform_bt_bluemoon(&config), 0);
	CHECK(!memcmp(config.radio, b, 27) && !memcmp(config.uart, b + 0x23, 18));
	CHECK(platform_bt_address(address) && !memcmp(address, "\6\5\4\3\2\1", 6));
	b[6] = 0x21;
	CHECK_INT(platform_bt_bluemoon(&config), -EINVAL);
	b[6] = 0x20;
	memset(b, 0xff, 6);
	CHECK_INT(platform_bt_bluemoon(&config), -EINVAL);
	bluemoon_phone.bluetooth = FW89_BT_NONE;
	memset(part, 0xff, sizeof(part));
}

static void test_identity(void) {
	uint8_t address[6];
	char serial[PLATFORM_USB_SERIAL_SIZE], other[PLATFORM_USB_SERIAL_SIZE];

	memset(part, 0xff, sizeof(part));
	CHECK(!platform_bt_address(address) && !platform_usb_serial(serial));
	put_address("\xff\xff\xff\xff\xff\xff");
	CHECK(!platform_bt_address(address) && !platform_usb_serial(serial));

	put_address("\x02\x11\x22\x33\x44\x55");
	CHECK(platform_bt_address(address) && !memcmp(address, "\x02\x11\x22\x33\x44\x55", 6));
	CHECK(platform_usb_serial(serial) && strlen(serial) == 12);
	CHECK(strspn(serial, "0123456789ABCDEF") == 12);
	CHECK(platform_usb_serial(other) && !strcmp(serial, other));
	uid++;
	CHECK(platform_usb_serial(other) && strcmp(serial, other));
	uid--;
	put_address("\x02\x11\x22\x33\x44\x56");
	CHECK(platform_usb_serial(other) && strcmp(serial, other));
	CHECK(!flash_held);
}

static void test_calibration(void) {
	uint8_t blk[0x60];
	struct power_calibration cal;

	memset(blk, 0xFF, sizeof(blk));
	blk[6] = 2; /* entries */
	blk[9] = 5; /* they start at 0x1C + 5 * 4 */
	uint8_t *e = blk + 0x30;
	e[0] = 2; /* another type first */
	e[1] = 0;
	put16(e + 2, 4);
	put16(e + 4, 4000);
	put16(e + 6, 8000);
	e += 8;
	e[0] = 0;
	e[1] = 0;
	put16(e + 2, 4);
	put16(e + 4, 3000);
	put16(e + 6, 6400);
	power_calibration_parse(blk, sizeof(blk), 1, &cal);
	CHECK(cal.found);
	CHECK_INT(cal.gain, 3000);
	CHECK_INT(cal.offset, 6400);
	power_calibration_parse(blk, sizeof(blk), 0, &cal);
	CHECK(!cal.found);
	power_calibration_parse(blk, 0x34, 1, &cal);
	CHECK(!cal.found);

	/* Several sets, as on two S68s: the last counts, an empty one doesn't. */
	blk[6] = 4;
	for (unsigned int i = 0; i < 2; i++) {
		e += 8;
		e[0] = 0;
		e[1] = 0;
		put16(e + 2, 4);
		put16(e + 4, i == 0 ? 3026 : 0xFFFF);
		put16(e + 6, 6494);
	}
	power_calibration_parse(blk, sizeof(blk), 1, &cal);
	CHECK(cal.found);
	CHECK_INT(cal.gain, 3026);
	CHECK_INT(cal.offset, 6494);
}

static void test_battery(void) {
	struct power_calibration cal = {.found = true, .version = 1, .gain = 3000, .offset = 6400};

	/* The emulator's codes for 3700 mV through 330k/220k (doc/hw/battery.md). */
	CHECK_INT(power_battery_mv(0xD37, 0x2C9, &cal), 3383 * 3000 / 1000 - 6400);
	CHECK_INT(power_battery_mv_nominal(0xD37, 0x2C9), 3704);
	CHECK_INT(power_battery_mv(0xD37, 0x2C9, NULL), 3704);
	CHECK_INT(power_battery_mv(0x800, 0x800, NULL), 0);
	/* The ADC's offset, clamped to +-30 as the stock does (facts 11, 30). */
	CHECK_INT(power_battery_mv(0xD37 + 20, 0x2C9 + 20, &cal), 3383 * 3000 / 1000 - 6400);
	CHECK_INT(power_battery_mv(0xD37 + 50, 0x2C9 + 50, &cal), (3383 + 20) * 3000 / 1000 - 6400);
	CHECK_INT(power_battery_mv(0xD37 - 50, 0x2C9 - 50, &cal), (3383 - 20) * 3000 / 1000 - 6400);
}

static void test_fullflash(const char *var) {
	const char *path = getenv(var);
	struct eelite_block b;
	struct power_calibration cal;

	if (path == NULL || *path == '\0') {
		printf("%s not set: skipping the phone's own calibration\n", var);
		return;
	}
	FILE *f = fopen(path, "rb");
	if (f == NULL) {
		fprintf(stderr, "%s: cannot open %s\n", var, path);
		failures++;
		return;
	}
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "EELITE") != 0)
			continue;
		uint8_t *region = malloc(r->size);
		CHECK(region != NULL);
		fseek(f, (long)(r->start - FW89_FLASH_BASE), SEEK_SET);
		CHECK_INT(fread(region, 1, r->size, f), r->size);
		CHECK_INT(eelite_find(region, r->size, 67, &b), 0);
		power_calibration_parse(b.data, b.size, b.version, &cal);
		printf("%s: block 67 version %u, %u bytes: gain %u offset %u\n", var, b.version, b.size,
		        cal.gain, cal.offset);
		CHECK(cal.found);
		CHECK(cal.gain > 2500 && cal.gain < 3500);
		/* Input parity with the stock EL71v45's GetAkku(0) (battery.md facts 9-11): its block 67
		   values, and mV = (code - the ADC's offset) * gain / 1000 - offset. */
		if (fw89_board()->phone == FW89_PHONE_EL71) {
			CHECK_INT(cal.gain, 3004);
			CHECK_INT(cal.offset, 6447);
			CHECK_INT(power_battery_mv(0xD37, 0x2C9, &cal), 3383 * 3004 / 1000 - 6447);
		}
		free(region);
	}
	fclose(f);
}

int main(void) {
	test_sg();
	test_nsg();
	test_device_ecc();
	test_identity();
	test_bluemoon();
	test_calibration();
	test_battery();
	test_fullflash(FULLFLASH_VAR);
	return check_result("test_power");
}
