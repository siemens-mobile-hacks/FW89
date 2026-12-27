/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phones' firmware after its Start piece (doc/sgold-start.md): apart from upd89.c, whose code
 * is the same in the other phones' images without it.
 */
#include <upd89/upd89.h>

#include <string.h>

/* The image header (tools/fw89img/README.md), and what the Start and the body agree on
 * (tools/sgold/contract.py). */
#define MAGIC        0x40u
#define ID           0x54u
#define SIZE         0x5Cu
#define CONTRACT     0xE0u /* "STRT", or "BODY" */
#define START_NUMBER 0xE4u
#define START_FORMAT 0xE6u /* of the body's header, as the Start takes it */
#define BODY_FORMAT  0xE4u
#define BODY_NEEDS   0xE6u /* the lowest number it wants */
#define ID_BYTES     8u

static uint32_t half(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8;
}

const struct upd89_file *upd89_body(const struct upd89 *u, const struct upd89_phone *p) {
	for (unsigned i = 0; p->gap_end && i < u->nfiles; i++)
		if (u->file[i].addr == p->gap_end)
			return &u->file[i];
	return NULL;
}

int upd89_check_body(const uint8_t *start, const uint8_t *body, uint32_t size, const struct upd89_phone *p) {
	if (memcmp(start + CONTRACT, "STRT", 4))
		return 0;
	if (size < UPD89_HEADER_BYTES || memcmp(body + MAGIC, "FW89", 4) ||
	        memcmp(body + CONTRACT, "BODY", 4) ||
	        (half(body + SIZE) | half(body + SIZE + 2) << 16) != size ||
	        half(body + BODY_FORMAT) != half(start + START_FORMAT) ||
	        half(body + BODY_NEEDS) > half(start + START_NUMBER))
		return UPD89_ERR_IMAGE;
	return strncmp((const char *)body + ID, p->image, ID_BYTES) ? UPD89_ERR_PHONE : 0;
}
