/* SPDX-License-Identifier: MIT */
/*
 * hal/dma: PL080 memory-to-memory 2D copies and fills on channel 2 (doc/hw/display.md facts
 * 54-58): a sub-rectangle between buffers of different strides in 32-bit and 16-bit elements,
 * fills of both widths, the pixels around the rectangle untouched, and the refusals.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../tap.h"

#define SW 96
#define SH 40
#define DW 120
#define DH 48

static uint16_t src[SW * SH] __attribute__((aligned(HAL_DCACHE_LINE)));
static uint16_t dst[DW * DH] __attribute__((aligned(HAL_DCACHE_LINE)));

static uint16_t sample(unsigned i) {
	return (uint16_t)(i * 0x9E37u + 0x4321u);
}

static void prepare(void) {
	for (unsigned i = 0; i < SW * SH; i++)
		src[i] = sample(i);
	for (unsigned i = 0; i < DW * DH; i++)
		dst[i] = 0xA5A5;
	hal_dcache_clean(src, sizeof(src));
	hal_dcache_clean(dst, sizeof(dst));
}

/* The w x h rectangle at (dx, dy) holds want(x, y); everything else is still 0xA5A5. */
static bool check(int dx, int dy, int w, int h, bool fill, uint16_t color, int sx, int sy) {
	hal_dcache_invalidate(dst, sizeof(dst));
	for (int y = 0; y < DH; y++) {
		for (int x = 0; x < DW; x++) {
			bool in = x >= dx && x < dx + w && y >= dy && y < dy + h;
			uint16_t want = !in  ? 0xA5A5
			                : fill ? color
			                       : src[(unsigned)(sy + y - dy) * SW + (unsigned)(sx + x - dx)];
			if (dst[y * DW + x] != want) {
				tap_diag("(%d,%d): 0x%04x, expected 0x%04x", x, y, dst[y * DW + x], want);
				return false;
			}
		}
	}
	return true;
}

static void test_copy(int sx, int sy, int dx, int dy, int w, int h, const char *what) {
	prepare();
	uint64_t t0 = hal_time_us();
	int ret = hal_dma_copy2d(&dst[dy * DW + dx], DW * 2, &src[sy * SW + sx], SW * 2,
	        (size_t)w * 2, (size_t)h);
	uint32_t us = (uint32_t)(hal_time_us() - t0);
	tap_eq_u32(what, 0, (uint32_t)ret);
	tap_ok(check(dx, dy, w, h, false, 0, sx, sy), "%s: rectangle copied, the rest untouched", what);
	tap_ok((DMAC_CH_CONFIG(2) & DMAC_CH_CONFIG_ENABLE) == 0, "%s: channel 2 off", what);
	tap_diag("%s: %dx%d in %u us", what, w, h, (unsigned)us);
}

static void test_fill(int dx, int dy, int w, int h, uint16_t color, const char *what) {
	prepare();
	int ret = hal_dma_fill2d(&dst[dy * DW + dx], DW * 2, color | (uint32_t)color << 16,
	        (size_t)w * 2, (size_t)h);
	tap_eq_u32(what, 0, (uint32_t)ret);
	tap_ok(check(dx, dy, w, h, true, color, 0, 0), "%s: rectangle filled, the rest untouched",
	        what);
}

static void test_errors(void) {
	tap_eq_u32("odd address refused", (uint32_t)-EINVAL,
	        (uint32_t)hal_dma_copy2d((uint8_t *)dst + 1, DW * 2, src, SW * 2, 8, 1));
	tap_eq_u32("too many rows refused", (uint32_t)-EINVAL,
	        (uint32_t)hal_dma_copy2d(dst, 0, src, 0, 8, HAL_DMA_MAX_ROWS + 1));
	tap_eq_u32("empty row refused", (uint32_t)-EINVAL,
	        (uint32_t)hal_dma_copy2d(dst, DW * 2, src, SW * 2, 0, 1));
}

HALTEST_SUITE(dma) {
	tap_eq_u32("init", 0, (uint32_t)hal_dma_init());
	test_copy(0, 0, 0, 0, SW, SH, "whole rows, 32-bit");
	test_copy(4, 2, 10, 3, 64, 30, "sub-rectangle, 32-bit");
	test_copy(3, 1, 7, 5, 33, 17, "odd geometry, 16-bit");
	test_copy(5, 0, 0, DH - 1, 1, 1, "one pixel");
	test_fill(2, 2, 100, 40, 0x07E0, "fill, 32-bit");
	test_fill(1, 3, 51, 9, 0xF81F, "fill, 16-bit");
	test_errors();
	hal_irq_disable(VIC_DMAC_CH2_IRQ);
}
