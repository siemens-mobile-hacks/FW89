/* SPDX-License-Identifier: MIT */
/*
 * The RAM-boot image's page CRCs (doc/ramboot.md, "Image check"; tools/ramboot/imgcrc.py writes
 * them). The descriptor at IMGCHECK_DESC points to a table after the loaded image, inside the
 * header's image size:
 *
 *   u32 page_crc[pages]                     CRC-32 (zlib) of each 4 KiB page of [0, table)
 *   u16 block_check[pages][16]              low 16 bits of the CRC-32 of each 256-byte block
 *   u32 table_crc                           CRC-32 of the two arrays
 *
 * The last page and its last block may be short. Page 0 and its first block are computed with the
 * header's SHA-256 field zeroed, as the SHA-256 itself is.
 *
 * The core (imgcheck_core.c) has no hardware access: hal/src/boot/imgcheck.c runs it on the
 * phone, test/host/hal/test_imgcheck.c on the host.
 */
#pragma once

#include <stdint.h>

#define IMGCHECK_DESC        0x84u
#define IMGCHECK_MAGIC       0x43524349u /* "ICRC" */
#define IMGCHECK_PAGE_SHIFT  12u
#define IMGCHECK_BLOCK_SHIFT 8u
#define IMGCHECK_PAGE        (1u << IMGCHECK_PAGE_SHIFT)
#define IMGCHECK_BLOCK       (1u << IMGCHECK_BLOCK_SHIFT)
#define IMGCHECK_BLOCKS      (IMGCHECK_PAGE / IMGCHECK_BLOCK)
#define IMGCHECK_SHA_OFF     0x64u
#define IMGCHECK_SHA_END     0x84u
/* Bad pages reported in detail: their kind, bad blocks and the first bad block's words. */
#define IMGCHECK_DETAIL      4u

/* Descriptor at IMGCHECK_DESC, little-endian. */
struct imgcheck_desc {
	uint32_t magic;
	uint32_t table;  /* offset of the table from the image start: the length the pages cover */
	uint32_t pages;  /* ceil(table / 4 KiB) */
	uint8_t page_shift, block_shift;
	uint16_t zero;
};

/* Slicing-by-4 tables of the reflected CRC-32 polynomial; 4 KiB, filled by imgcheck_crc_init(). */
struct imgcheck_crc {
	uint32_t t[4][256];
};

struct imgcheck_io {
	void (*putc)(char c);
	/* Called between pages and report lines: serves the watchdogs. */
	void (*poll)(void);
	uint32_t (*now_us)(void);
	uint32_t cpu_mhz;
};

enum imgcheck_result {
	IMGCHECK_OK,
	IMGCHECK_NO_TABLE, /* the descriptor's slot is erased (0xFF): an image without a table */
	IMGCHECK_BAD,      /* reported */
};

void imgcheck_crc_init(struct imgcheck_crc *c);
/* zlib's crc32(crc, p, n): pre- and post-inverted. */
uint32_t imgcheck_crc32(const struct imgcheck_crc *c, uint32_t crc, const uint8_t *p, uint32_t n);

/*
 * Checks the image at `image` (its header first) and prints one line "imgcheck: <which> ok ..."
 * or a report. Reads only `image` and the tables.
 */
enum imgcheck_result imgcheck_run(const uint8_t *image, uint32_t image_max, char which,
                                  const struct imgcheck_crc *c, const struct imgcheck_io *io);
