/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct usb_disk {
	const char *label;
	uint32_t sectors;
	bool writable;
	void *ctx;
	/* A write without data: the host sent these sectors, but they were not taken. */
	bool (*transfer)(void *ctx, bool write, uint32_t lba, unsigned count, void *data);
	bool (*sync)(void *ctx);
	void (*release)(void *ctx);
	uint32_t sense;
	bool ejected;
	bool opening; /* answers "becoming ready" */
};

void usb_card_open(struct usb_disk *disk);
bool usb_card_changed(void);
/* Lists every file, which takes seconds. Calls idle between files and gives up once it returns false.
 * No file disk may transfer until all of them are open: they share one FatFs. */
void usb_files_open(struct usb_disk *disk, const char *path, bool (*idle)(void *), void *arg);
bool usb_msc_poll(struct usb_disk *disks, unsigned count);
