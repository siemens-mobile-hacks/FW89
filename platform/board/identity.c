/* SPDX-License-Identifier: MIT */
/* What tells this phone from others: the Bluetooth address and the USB serial number. */
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <platform/bluetooth.h>
#include <platform/usb.h>
#include "../dsp/sha256.h"
#include "../power/eelite.h"

#define BT_ADDRESS_BLOCK 218

#ifndef IDENTITY_PTR
#define IDENTITY_PTR(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif

bool platform_bt_address(uint8_t address[6]) {
	static const uint8_t zero[6], blank[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
	const struct fw89_board *board = fw89_board();

	for (size_t i = 0; i < board->region_count; i++) {
		const struct fw89_board_region *r = &board->regions[i];
		struct eelite_block b;

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		if (eelite_find(IDENTITY_PTR(r->start), r->size, BT_ADDRESS_BLOCK, &b) || b.size != 6 ||
		    !memcmp(b.data, zero, 6) || !memcmp(b.data, blank, 6))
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
