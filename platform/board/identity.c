/* SPDX-License-Identifier: MIT */
/* What tells this phone from others: the Bluetooth address and the USB serial number. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <platform/bluetooth.h>
#include <platform/usb.h>
#include "../dsp/sha256.h"
#include "../power/eelite.h"
#include "../power/eeprom_region.h"

#define BT_ADDRESS_BLOCK 218
#define BLUEMOON_BYTES   60

#ifndef IDENTITY_PTR
#define IDENTITY_PTR(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif

static bool usable(const uint8_t address[6]) {
	static const uint8_t zero[6], blank[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
	return memcmp(address, zero, 6) != 0 && memcmp(address, blank, 6) != 0;
}

/* The UART's divider of 13 MHz in the record, the only rates the stock takes; it has 57600 and
 * 921600 too, but refuses the one and FW89's driver doesn't go below 115200. */
static unsigned bluemoon_baud(const uint8_t uart[18]) {
	switch (uart[9] << 8 | uart[10]) {
		case 0x70:
			return 115200;
		case 0x37:
			return 230400;
		case 0x1b:
			return 460800;
		default:
			return 0;
	}
}

/* b->data points at data, which has the block's first BLUEMOON_BYTES bytes. */
static int read_block(uint32_t start, uint32_t size, uint8_t data[BLUEMOON_BYTES],
        struct eelite_block *b) {
	const bool held = eeprom_hold();
	int ret = eelite_find(IDENTITY_PTR(start), size, BT_ADDRESS_BLOCK, b);

	if (ret == 0)
		memcpy(data, b->data, b->size < BLUEMOON_BYTES ? b->size : BLUEMOON_BYTES);
	b->data = data;
	return eeprom_release(held, ret);
}

int platform_bt_bluemoon(struct platform_bluemoon *out) {
	const struct fw89_board *board = fw89_board();
	struct eelite_block b;
	uint8_t data[BLUEMOON_BYTES];

	if (board->bluetooth != FW89_BT_BLUEMOON)
		return -ENODEV;
	if (!board->eelite || read_block(board->eelite, SGOLD_EELITE_BYTES, data, &b))
		return -ENOENT;
	/* The stock's own checks: the size, the version, and in the seventh byte what has to be set. */
	if (b.size != BLUEMOON_BYTES || b.version >= 6 || (b.data[6] & 0x27) != 0x20 || !usable(b.data))
		return -EINVAL;
	memcpy(out->radio, b.data, sizeof(out->radio));
	memcpy(out->uart, b.data + 0x23, sizeof(out->uart));
	out->baud = bluemoon_baud(out->uart);
	out->fc22 = board->bluetooth_fc22;
	return out->baud ? 0 : -EINVAL;
}

bool platform_bt_address(uint8_t address[6]) {
	const struct fw89_board *board = fw89_board();
	struct platform_bluemoon config;

	if (!platform_bt_bluemoon(&config)) {
		for (unsigned i = 0; i < 6; i++)
			address[i] = config.radio[5 - i];
		return true;
	}

	for (size_t i = 0; i < board->region_count; i++) {
		const struct fw89_board_region *r = &board->regions[i];
		struct eelite_block b;
		uint8_t data[BLUEMOON_BYTES];

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		if (read_block(r->start, r->size, data, &b) || b.size != 6 || !usable(b.data))
			return false;
		memcpy(address, b.data, 6);
		return true;
	}
	return false;
}

/* The factory address makes the number differ between any two phones. The chip's ID, which nobody
 * outside knows, keeps the address from being found again by trying them all. */
bool platform_usb_serial(char serial[PLATFORM_USB_SERIAL_SIZE]) {
	struct {
		char what[16];
		uint32_t chip[3];
		uint8_t address[6];
		uint8_t pad[2];
	} in = {.what = "FW89 USB serial"};
	uint8_t digest[SHA256_BYTES];

	if (!platform_bt_address(in.address))
		return false;
	hal_board_chip_uid(in.chip);
	fw89_sha256(&in, sizeof(in), digest);
	for (unsigned i = 0; i < (PLATFORM_USB_SERIAL_SIZE - 1) / 2; i++)
		snprintf(serial + 2 * i, 3, "%02X", digest[i]);
	return true;
}
