/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>

#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <platform/apps_area.h>
#include <platform/flashmap.h>

#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
#include "fw89_sgold_storage.h"
#endif

#if !defined(CONFIG_FW89_RAMBOOT) && \
        (defined(CONFIG_PMB887X_SGOLD_FULL) || defined(FW89_FLASH_APPS_MIN))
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

/* The free stock space of the phone's layout (D111): only known once storage has found the map. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	const struct fw89_sgold_map *map = fw89_sgold_stock_map();
	unsigned n = 0;

	if (!map)
		return 0;
	for (unsigned i = 0; i < map->apps_runs; i++) {
		uint32_t start = map->apps[i].start ? map->apps[i].start : image_end(SGOLD_SECTOR);
		if (start < map->apps[i].end)
			n = add(out, n, max, start, map->apps[i].end, SGOLD_SECTOR);
	}
	uint32_t start, end = fw89_sgold_apps_more(&start);
	return add(out, n, max, start, end, SGOLD_SECTOR);
}

uint32_t apps_area_flashed_end(void) {
	const struct fw89_sgold_map *map = fw89_sgold_stock_map();
	return map && map->apps_runs ? map->apps[map->apps_runs - 1].end : 0;
}

#elif defined(HAVE_APPS_AREA)
/* From the end of the fw region, or of an image that runs past it (EL71/E71), to /data, wherever
 * that starts on this phone (D154): known once the storage found it. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	const uint32_t block = fw89_board()->flash_block;
	uint32_t start = FW89_FLASH_FW_START + FW89_FLASH_FW_SIZE;

	if (image_end(block) > start)
		start = image_end(block);
	return add(out, 0, max, start, flashmap_data()->start, block);
}

uint32_t apps_area_flashed_end(void) {
	return FW89_FLASH_APPS_MIN;
}

#else
/* A RAM boot's core is not the one packages are linked to; the S66 diagnostic has no store. */
unsigned apps_area_spans(struct apps_span *out, unsigned max) {
	(void)out;
	(void)max;
	return 0;
}

uint32_t apps_area_flashed_end(void) {
	return 0;
}
#endif
