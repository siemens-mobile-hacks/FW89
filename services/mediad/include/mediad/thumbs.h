/* SPDX-License-Identifier: MIT */
/*
 * The thumbnail pack: one file of cover images, decoded once and scaled to the three sizes of
 * the board's density (doc/ui/tokens.json "cover": thumb, widget, player), RGB565 little
 * endian, square, centre-cropped.
 *
 * Layout: struct mdt_file_header, then records appended one after the other: struct
 * mdt_record, then the pixels of each size whose bit is set in .mask, smallest first. The key
 * is a hash of the compressed picture (never 0). A pack over its size budget stores new covers
 * without the player size (bit MDT_PLAYER clear); the UI then shows the widget size as it is.
 */
#ifndef FW89_MEDIAD_THUMBS_H
#define FW89_MEDIAD_THUMBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MDT_SIZES 3
enum {
	MDT_THUMB,
	MDT_WIDGET,
	MDT_PLAYER
};

#define MDT_MAGIC        "FW89THB"
#define MDT_VERSION      1
#define MDT_RECORD_MAGIC 0x31424854u /* "THB1" */

struct mdt_file_header {
	char magic[8];
	uint32_t version;
	uint16_t sizes[MDT_SIZES];
	uint16_t reserved;
};

struct mdt_record {
	uint32_t magic;
	uint32_t key;
	uint32_t mask;
};

struct mdt_entry {
	uint32_t key;
	uint32_t off; /* of the record */
	uint32_t mask;
};

struct mdt {
	int fd;
	uint16_t sizes[MDT_SIZES];
	uint32_t n;
	uint64_t file_size;
	struct mdt_entry *e; /* sorted by key */
};

enum {
	MDT_OK = 0,
	MDT_ERR_IO = -1,
	MDT_ERR_FORMAT = -2,
	MDT_ERR_MISSING = -3,
	MDT_ERR_TOO_BIG = -4, /* over the pixel or input limit */
	MDT_ERR_DECODE = -5,  /* not a decodable JPEG or PNG */
	MDT_ERR_NOMEM = -6,
};

/* Opens a pack and indexes its records (12 bytes of RAM per cover). A missing file opens as
 * an empty pack. */
int mdt_open(struct mdt *t, const char *path);
void mdt_close(struct mdt *t);
/* The record's size mask, 0 if absent. */
uint32_t mdt_mask(const struct mdt *t, uint32_t key);
/* Reads one size into px (edge * edge pixels); returns the edge length or MDT_ERR_*. */
int mdt_get(struct mdt *t, uint32_t key, unsigned size, uint16_t *px, size_t cap_px);
/* Bytes the records take that no key in keep (sorted) refers to. */
uint64_t mdt_garbage(const struct mdt *t, const uint32_t *keep, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif
