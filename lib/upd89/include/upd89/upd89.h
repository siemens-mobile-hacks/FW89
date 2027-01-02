/* SPDX-License-Identifier: MIT */
/*
 * Firmware update files, .upd89 (doc/updates.md): a zip with a manifest and the .bin files it
 * places in the flash. This reads the manifest and the zip's directory and checks that the files
 * may be written; it writes nothing.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UPD89_MANIFEST       "manifest"
#define UPD89_MANIFEST_MAX   8192u
#define UPD89_FILES          16
#define UPD89_FLASH_BASE     0xA0000000u
#define UPD89_HEADER_BYTES   0x100u

enum upd89_error {
	UPD89_OK,
	UPD89_ERR_READ = -1,     /* the file could not be read */
	UPD89_ERR_FORMAT = -2,   /* not a zip, or one FW89 can't read */
	UPD89_ERR_MANIFEST = -3, /* no manifest, or a bad line in it */
	UPD89_ERR_MISSING = -4,  /* the manifest names a file the zip doesn't have */
	UPD89_ERR_RANGE = -5,    /* a file outside the firmware and apps areas */
	UPD89_ERR_OVERLAP = -6,  /* two files in one place */
	UPD89_ERR_PHONE = -7,    /* for other phones */
	UPD89_ERR_IMAGE = -8,    /* no FW89 image where the firmware starts */
	UPD89_ERR_DAMAGED = -9,  /* a file's contents don't match its CRC */
	UPD89_ERR_MEMORY = -10,
};

struct upd89_file {
	char name[64];
	uint32_t addr;   /* CPU address in the flash */
	uint32_t size;   /* bytes written */
	uint32_t packed; /* bytes in the zip */
	uint32_t data;   /* where they start in the zip */
	uint32_t crc;
	bool deflated;
};

struct upd89 {
	char name[64];
	char version[32];
	char description[512];
	char sdk[12]; /* the firmware's SDK, "1.2"; empty: from before the files said it */
	char images[64]; /* the image ids it is for, separated by spaces; empty: not said */
	char layouts[64]; /* the flash layouts it is for, as images; empty: for phones with one only */
	unsigned nfiles;
	struct upd89_file file[UPD89_FILES]; /* by address */
	uint32_t total;                      /* bytes written, all files */
};

struct upd89_source {
	/* Reads exactly len bytes at off: 0, or non-zero. */
	int (*read)(void *ctx, uint32_t off, void *buf, uint32_t len);
	/* Raw deflate data in one go: the bytes made, or negative. */
	long (*inflate)(void *out, size_t out_len, const void *in, size_t in_len);
	void *ctx;
	uint32_t size;
};

int upd89_open(struct upd89 *u, const struct upd89_source *src);

/* The phone as the checks need it. */
struct upd89_phone {
	const char *image;         /* the image id in the header of FW89's flash image for it */
	const char *board;         /* its board's name: an image of that one phone */
	const char *layout; /* its flash layout, or NULL if the image's phones all have the same */
	uint32_t fw_start, fw_size;
	/* What the image leaves out of the firmware's region, both 0 for nothing: such an image comes
	 * as two files, one up to the gap and one from its end on. */
	uint32_t gap_start, gap_end;
	uint32_t end;              /* the first address after the apps area */
	const uint32_t (*kept)[2]; /* {start, size} of what is never written */
	unsigned nkept;
};
/* Every file inside [fw_start, end), clear of what is kept and of the others; for this phone and
 * its layout; and a firmware that is written at all starts at fw_start, with both its files. */
int upd89_check(const struct upd89 *u, const struct upd89_phone *p);
/* The file whose first bytes must be a FW89 image (upd89_check_header), or NULL. */
const struct upd89_file *upd89_firmware(const struct upd89 *u, const struct upd89_phone *p);
/* The bytes from fw_start to the end of the firmware's last file, the gap included; 0 without one. */
uint32_t upd89_firmware_size(const struct upd89 *u, const struct upd89_phone *p);
/* HEAD: the first UPD89_HEADER_BYTES of the firmware's file; SIZE: upd89_firmware_size(). */
int upd89_check_header(const uint8_t *head, uint32_t size, const struct upd89_phone *p);
/* The firmware's file after the gap. START: the first bytes of the one before it, which passed
 * upd89_check_header(). If that is a Start piece (doc/sgold-start.md), BODY, the first bytes of this
 * one, must be a header it starts, of SIZE bytes. An image from before it has none there. */
const struct upd89_file *upd89_body(const struct upd89 *u, const struct upd89_phone *p);
int upd89_check_body(const uint8_t *start, const uint8_t *body, uint32_t size, const struct upd89_phone *p);

/* CRC-32 as zip has it; start with 0. */
uint32_t upd89_crc32(uint32_t crc, const void *data, size_t len);
