/* SPDX-License-Identifier: MIT */
/*
 * The bootcore's service hook (doc/hw/uart-boot.md facts 20-28). A cable flasher's loader reaches
 * the phone through the bootcore's service mode, which runs an unsigned loader only when
 * MD5(boot key) matches the bootcore's HASH. Without a key in the loader it asks the firmware in
 * the slot through the header at 0xA008FE00: the stock firmware returns the phone's boot key, so
 * any flasher works on a stock phone. Without this header an installed FW89 would leave only
 * loaders that carry the phone's own key.
 *
 * The SGOLD bootcores and the S75's read the same header at 0xA0080100, right after the image's
 * first 0x100 bytes: the link script puts it there in every flash image, with __start after it,
 * and a second copy at 0xA008FE00 in the SGOLD2 images (doc/hw/uart-boot.md facts 29-31).
 *
 * The hook returns the boot key from EEPROM block 52 (or 320) in place in EELITE; the bootcore
 * checks it against its HASH itself. It runs in the bootcore, before FW89's start-up: no .data,
 * no .bss, no hardware, nothing but flash reads and the bootcore's stack. The link script keeps
 * this file and eelite.c in the image's first erase block, with the header, so that the hook
 * works whatever state the rest of the slot is in: the flasher kit writes that block first.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>

#include "eelite.h"

#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_E71 || FW89_IMAGE_HAS_S75 || FW89_IMAGE_HAS_S68 || \
        FW89_IMAGE_HAS_S66

#define BOOTSVC_MAGIC 0x534C0200u /* "LS" and version 0x0200: what the bootcore accepts */
#define BKEY_SIZE     16u

/* EELITE of every phone of this image, not read from fw89_boards, whose data lies outside the
 * first erase block. eelite_flat() accepts only a region with EELITE's own header. */
static const struct {
	uintptr_t start;
	uint32_t size;
} eelites[] = {
#if FW89_IMAGE_HAS_S66
        /* tools/sgold/package.py: layout A (S66, S65, CX65, CX70, M65), then the others. */
        {0xA0FE0000u, 0x00020000u},
        {0xA0020000u, 0x00020000u},
#else
        /* EL71, E71, S68; the S75's is half the size (tools/re/stock_bootsvc.py). */
        {0xA0040000u, 0x00040000u},
        {0xA0040000u, 0x00020000u},
#endif
};

struct bootsvc_header {
	uint32_t magic;
	const uint8_t *(*hook)(void);
	uint32_t reserved;
};

static bool erased(const uint8_t *p, uint32_t n) {
	for (uint32_t i = 0; i < n; i++)
		if (p[i] != 0xFF)
			return false;
	return true;
}

static const uint8_t *bootsvc_key(void) {
	static const uint16_t blocks[] = {52, 320};

	for (unsigned int e = 0; e < sizeof(eelites) / sizeof(eelites[0]); e++)
		for (unsigned int i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++) {
			uint32_t len;
			const uint8_t *key = eelite_flat((const uint8_t *)eelites[e].start, eelites[e].size,
			                                 blocks[i], &len);
			if (key != NULL && len >= BKEY_SIZE && !erased(key, BKEY_SIZE))
				return key;
		}
	return NULL;
}

/* Global so that the link script's EXTERN() pulls this file out of libarch.a. Every bootcore
 * reads one of two places: 0xA0080100 (SGOLD, S75) or 0xA008FE00 (EL71, E71, S68). */
extern const struct bootsvc_header fw89_bootsvc;
__attribute__((section(".fw89.bootsvc"), used))
const struct bootsvc_header fw89_bootsvc = {BOOTSVC_MAGIC, bootsvc_key, 0xFFFFFFFFu};
#if !FW89_IMAGE_HAS_S66
__attribute__((section(".fw89.bootsvc_fe00"), used))
const struct bootsvc_header fw89_bootsvc_fe00 = {BOOTSVC_MAGIC, bootsvc_key, 0xFFFFFFFFu};
#endif

#else

/* Images without the hook: the link script's EXTERN() still needs the symbol. */
extern const uint32_t fw89_bootsvc;
const uint32_t fw89_bootsvc = 0;

#endif
