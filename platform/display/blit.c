/* SPDX-License-Identifier: MIT */
/* RGB565 rectangle copies and fills on hal/dma (platform/blit.h). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <platform/blit.h>

static hal_mutex_t lock;
static bool ready;

int blit_init(void) {
	if (ready)
		return 0;
	int ret = hal_dma_init();
	if (ret < 0)
		return ret;
	hal_mutex_init(&lock);
	ready = true;
	return 0;
}

/* The rows' span in memory: the first pixel to the last. */
static size_t span(const void *base, int stride, int w, int h) {
	/* Neither the PL080's 32-bit byte span nor the cache end address may wrap. */
	uint64_t bytes = ((uint64_t)(h - 1) * (unsigned)stride + (unsigned)w) * 2u;
	if (bytes > UINT32_MAX || bytes > UINTPTR_MAX - (uintptr_t)base)
		return 0;
	return (size_t)bytes;
}

/*
 * After the DMA: the whole cache lines inside the destination's span are invalidated, so the
 * CPU reads what the DMA wrote. The span's partial first and last lines may hold other data that
 * another thread uses meanwhile, so they stay; the destination pixels in them are written again
 * by the CPU, which makes those cached lines right too.
 */
static void finish(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride,
        uint16_t color, int w, int h, size_t dst_bytes) {
	uintptr_t start = (uintptr_t)dst, end = start + dst_bytes;
	uintptr_t a0 = (start + HAL_DCACHE_LINE - 1) & ~(uintptr_t)(HAL_DCACHE_LINE - 1);
	uintptr_t a1 = end & ~(uintptr_t)(HAL_DCACHE_LINE - 1);

	if (a1 > a0)
		hal_dcache_invalidate((void *)a0, a1 - a0);
	else
		a0 = a1 = end;
	for (int y = 0; y < h; y++) {
		uint16_t *row = dst + (size_t)y * (size_t)dst_stride;
		if ((uintptr_t)row >= a0 && (uintptr_t)(row + w) <= a1)
			continue;
		for (int x = 0; x < w; x++) {
			uintptr_t at = (uintptr_t)&row[x];
			if (at < a0 || at >= a1)
				row[x] = src ? src[(size_t)y * (size_t)src_stride + (size_t)x] : color;
		}
	}
}

int blit_copy16(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride, int w, int h) {
	if (!ready)
		return -ENODEV;
	if (!dst || !src || w <= 0 || h <= 0 || h > HAL_DMA_MAX_ROWS || dst_stride < 0 ||
	        src_stride < 0)
		return -EINVAL;
	/* The caller can fall back to the CPU. Never fault on a paged asset under the lock. */
	size_t src_bytes = span(src, src_stride, w, h);
	size_t dst_bytes = span(dst, dst_stride, w, h);
	if (!src_bytes || !dst_bytes)
		return -EINVAL;
	if (!hal_dma_reachable(src, src_bytes) || !hal_dma_reachable(dst, dst_bytes))
		return -EFAULT;
	hal_mutex_lock(&lock);
	hal_dcache_clean(src, src_bytes);
	/* Dirty lines must not be evicted over the DMA's data. */
	hal_dcache_clean(dst, dst_bytes);
	int ret = hal_dma_copy2d(dst, (size_t)dst_stride * 2u, src, (size_t)src_stride * 2u,
	        (size_t)w * 2u, (size_t)h);
	if (ret == 0)
		finish(dst, dst_stride, src, src_stride, 0, w, h, dst_bytes);
	hal_mutex_unlock(&lock);
	return ret;
}

int blit_fill16(uint16_t *dst, int dst_stride, uint16_t color, int w, int h) {
	if (!ready)
		return -ENODEV;
	if (!dst || w <= 0 || h <= 0 || h > HAL_DMA_MAX_ROWS || dst_stride < 0)
		return -EINVAL;
	size_t dst_bytes = span(dst, dst_stride, w, h);
	if (!dst_bytes)
		return -EINVAL;
	if (!hal_dma_reachable(dst, dst_bytes))
		return -EFAULT;
	hal_mutex_lock(&lock);
	hal_dcache_clean(dst, dst_bytes);
	int ret = hal_dma_fill2d(dst, (size_t)dst_stride * 2u, color | (uint32_t)color << 16,
	        (size_t)w * 2u, (size_t)h);
	if (ret == 0)
		finish(dst, dst_stride, NULL, 0, color, w, h, dst_bytes);
	hal_mutex_unlock(&lock);
	return ret;
}
