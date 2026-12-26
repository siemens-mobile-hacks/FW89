/* SPDX-License-Identifier: MIT */
/*
 * What a PC sees of a sieffs volume while the phone goes on writing to it (doc/usb.md, "The phone
 * writes too"). The PC works on the files as they were listed: a file the phone deletes or replaces
 * moves to a hidden name, one it changes in place is copied there first, and additions at the end
 * need neither. Saving the PC's changes keeps both files where the two sides changed the same one.
 *
 * fs/sieffs/sieffs_vfs.c calls this with the volume's lock held (NuttX patch 0016). Paths start at
 * the volume's root, results are the driver's.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sieffs.h"

struct usb_record {
	struct usb_record *next;
	enum { USB_OWN, USB_MOVED, USB_HANDLE } kind;
	char *path;  /* where the phone's file, the moved one or the open one is now */
	char *fresh; /* its path once a rename has succeeded */
	/* OWN: the PC doesn't know this file, or not in this state. */
	bool dir;
	bool holds;   /* the PC still reads its content */
	bool changed; /* more than its name */
	/* MOVED: the PC reads FROM at PATH. */
	char *from;
	bool hidden;
	/* HANDLE: open for writing by the phone. */
	sieffs_file_t *file;
	bool keep; /* the PC still reads what it holds */
};

struct usb_snapshot {
	sieffs_volume_t *vol;
	struct usb_record *records;
	unsigned count;
	uint32_t id;
	bool recorded; /* a replacement: what it left is settled at the end */
	uint32_t epoch; /* a file the PC reads was copied: open ones have to be opened again */
	sieffs_stat_t st;
};

/* Also deletes or restores what a session that lost power left. */
void usb_snapshot_begin(struct usb_snapshot *s, sieffs_volume_t *vol);
/* Deletes a hidden file. False when there is none left, and the session is over. */
bool usb_snapshot_end(struct usb_snapshot *s);

/* The phone's side. */
int usb_snapshot_open(struct usb_snapshot *s, const char *path, int flags, uint8_t *piece,
                      sieffs_file_t *file, struct usb_record **handle);
int usb_snapshot_write(struct usb_snapshot *s, struct usb_record *handle, uint32_t pos);
int usb_snapshot_truncate(struct usb_snapshot *s, struct usb_record *handle, uint32_t size);
void usb_snapshot_close(struct usb_snapshot *s, struct usb_record *handle);
int usb_snapshot_unlink(struct usb_snapshot *s, const char *path);
int usb_snapshot_mkdir(struct usb_snapshot *s, const char *path);
int usb_snapshot_rmdir(struct usb_snapshot *s, const char *path);
int usb_snapshot_rename(struct usb_snapshot *s, const char *from, const char *to);
/* A name in the root the phone doesn't list. */
bool usb_snapshot_hidden(const char *name);

/* The PC's side. */
const char *usb_snapshot_source(struct usb_snapshot *s, const char *path);
/* Whether a folder's entry is one the PC sees, and as what. */
bool usb_snapshot_entry(struct usb_snapshot *s, const char *path, uint8_t *is_dir, uint32_t *size, uint16_t *attributes);

/* Saving. 1 when the phone's file got another name. FLAGS: platform/usb.h. */
int usb_snapshot_put(struct usb_snapshot *s, const char *temp, const char *path, bool phone_wins, unsigned flags);
int usb_snapshot_mark(struct usb_snapshot *s, const char *path, unsigned flags);
int usb_snapshot_remove(struct usb_snapshot *s, const char *path, bool dir);
int usb_snapshot_make_dir(struct usb_snapshot *s, const char *path);
int usb_snapshot_recase(struct usb_snapshot *s, const char *from, const char *to);
