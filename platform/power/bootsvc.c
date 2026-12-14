/* SPDX-License-Identifier: MIT */
/*
 * The bootcore's service hook (doc/hw/uart-boot.md facts 20-28). A cable flasher's loader reaches
 * the phone through the bootcore's service mode, which runs an unsigned loader only when
 * MD5(boot key) matches the bootcore's HASH. Without a key in the loader it asks the firmware in
 * the slot through the header at 0xA008FE00: the stock firmware returns the phone's boot key, so
 * any flasher works on a stock phone. Without this header an installed FW89 would leave only
 * loaders that carry the phone's own key.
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

#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_E71

#define BOOTSVC_MAGIC 0x534C0200u /* "LS" and version 0x0200: what the bootcore accepts */
#define BKEY_SIZE     16u
/* EELITE on both phones of this image (boards/el71.toml, boards/e71.toml): not read from
 * fw89_boards, whose data lies outside the first erase block. */
#define EELITE_START 0xA0040000u
#define EELITE_SIZE  0x00040000u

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

	for (unsigned int i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++) {
		uint32_t len;
		const uint8_t *key = eelite_flat((const uint8_t *)EELITE_START, EELITE_SIZE, blocks[i], &len);
		if (key != NULL && len >= BKEY_SIZE && !erased(key, BKEY_SIZE))
			return key;
	}
	return NULL;
}

/* Global so that the link script's EXTERN() pulls this file out of libarch.a. */
extern const struct bootsvc_header fw89_bootsvc;
__attribute__((section(".fw89.bootsvc"), used))
const struct bootsvc_header fw89_bootsvc = {BOOTSVC_MAGIC, bootsvc_key, 0xFFFFFFFFu};

#else

/* Images without the hook: the link script's EXTERN() still needs the symbol. */
extern const uint32_t fw89_bootsvc;
const uint32_t fw89_bootsvc = 0;

#endif
