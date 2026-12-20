/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct usb_disk {
	const char *label;
	uint32_t sectors;
	bool writable;
	void *ctx;
	bool (*transfer)(void *ctx, bool write, uint32_t lba, unsigned count, void *data);
	bool (*sync)(void *ctx);
	void (*release)(void *ctx);
	uint32_t sense;
	bool ejected;
};

void usb_card_open(struct usb_disk *disk);
bool usb_card_changed(void);
void usb_files_open(struct usb_disk *disk, const char *path);
bool usb_msc_poll(struct usb_disk *disks, unsigned count);
