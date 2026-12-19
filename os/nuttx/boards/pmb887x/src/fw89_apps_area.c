/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <platform/apps_area.h>

#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
#include "fw89_sgold_storage.h"
#endif

#if !defined(CONFIG_FW89_RAMBOOT) && \
        (defined(CONFIG_PMB887X_SGOLD_FULL) || defined(FW89_FLASH_APPS_SPANS))
#define HAVE_APPS_AREA
#endif

#ifdef HAVE_APPS_AREA
extern const uint8_t _fw89_image_end[];

static inline uint32_t image_end(uint32_t block) {
	return ((uint32_t)(uintptr_t)_fw89_image_end + block - 1) & ~(block - 1);
}

static unsigned add(struct apps_span *out, unsigned n, unsigned max, uint32_t start, uint32_t end,
                    uint32_t block) {
	if (n >= max || start >= end)
		return n;
	out[n] = (struct apps_span){.start = start, .size = end - start, .block = block};
	return n + 1;
}
#endif

#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
/* The stock's sector size on every SGOLD layout (doc/hw/sgold-flash.md). */
#define SGOLD_SECTOR 0x20000u

/* The pooled S66 disk's sector tag (fw89_sgold_storage.c): the disk took that space. */
static bool pooled(uint32_t addr) {
	return !memcmp((const void *)(uintptr_t)addr, "FW89\0\0\0", 8);
}

/* The free stock space of the phone's layout (D111): only known once storage has found the map. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	const struct fw89_sgold_map *map = fw89_sgold_stock_map();
	unsigned n = 0;

	if (!map)
		return 0;
	for (unsigned i = 0; i < map->apps_runs; i++) {
		uint32_t start = map->apps[i].start ? map->apps[i].start : image_end(SGOLD_SECTOR);
		if (start < map->apps[i].end && !pooled(start))
			n = add(out, n, max, start, map->apps[i].end, SGOLD_SECTOR);
	}
	return n;
}

#elif defined(HAVE_APPS_AREA)
/* The board file's apps regions; with FW89_FLASH_APPS_AFTER_IMAGE the first one starts at the
 * erase block after the image, which may run into it (EL71/E71 until FFmpeg is a package). */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	static const uint32_t spans[FW89_FLASH_APPS_COUNT][2] = FW89_FLASH_APPS_SPANS;
	const uint32_t block = fw89_board()->flash_block;
	unsigned n = 0;

	for (unsigned i = 0; i < FW89_FLASH_APPS_COUNT; i++) {
		uint32_t start = spans[i][0], end = spans[i][0] + spans[i][1];
#ifdef FW89_FLASH_APPS_AFTER_IMAGE
		if (start == FW89_FLASH_FW_START + FW89_FLASH_FW_SIZE && image_end(block) > start)
			start = image_end(block);
#endif
		n = add(out, n, max, start, end, block);
	}
	return n;
}

#else
/* A RAM boot's core is not the one packages are linked to; the S66 diagnostic has no store. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	(void)out;
	(void)max;
	return 0;
}
#endif
