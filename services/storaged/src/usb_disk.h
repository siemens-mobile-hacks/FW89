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
	bool (*dirty)(void *ctx);
	void (*release)(void *ctx);
	uint32_t sense;
	bool ejected;
	bool flush;   /* ejected or stopped: the host has its answer, the worker saves */
	bool opening; /* being listed or saved: answers "becoming ready" */
};

/* What the worker shows of the work on the disks. */
struct usb_work {
	uint32_t read, written, unsaved;  /* sectors */
	uint32_t files;                   /* listed */
	uint64_t listed;                  /* their bytes */
	uint32_t done, total;             /* of the save, about a sector each */
	unsigned saves;                   /* that changed files */
	unsigned conflicts;               /* files the phone changed too or that are write-protected, kept under another name */
	char left_out[56];                /* names of files the last save went without, as STORAGED_REQ_USB_UNSAVED */
	/* Called between the parts of a save in the background, or NULL. It may answer commands for
	 * other disks. */
	void (*step)(void);
};
extern struct usb_work usb_work;

struct storaged_usb_status;
void usb_publish(const struct storaged_usb_status *status);
void usb_card_open(struct usb_disk *disk);
void usb_card_busy(void); /* counted for the phone's user */
bool usb_card_changed(void);
/* Lists every file, which takes seconds. Calls idle between files and gives up once it returns false.
 * No file disk may transfer until all of them are open: they share one FatFs. */
void usb_files_open(struct usb_disk *disk, const char *path, bool (*idle)(void *), void *arg);
bool usb_msc_poll(struct usb_disk *disks, unsigned count);
