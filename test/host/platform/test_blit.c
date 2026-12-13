/* SPDX-License-Identifier: MIT */
/* Blits must reject card-backed addresses before taking the lock or touching the cache. */
#include <errno.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <platform/blit.h>

#include "../lib/check.h"

static uint16_t src[16], dst[16];
static uintptr_t paged;
static int dma_calls, cache_calls, locks;

bool hal_dma_reachable(const void *addr, size_t len) {
	return paged < (uintptr_t)addr || paged - (uintptr_t)addr >= len;
}

int hal_dma_init(void) {
	return 0;
}

int hal_dma_copy2d(void *d, size_t ds, const void *s, size_t ss, size_t w, size_t h) {
	(void)d;
	(void)ds;
	(void)s;
	(void)ss;
	(void)w;
	(void)h;
	dma_calls++;
	return -EIO;
}

int hal_dma_fill2d(void *d, size_t ds, uint32_t pattern, size_t w, size_t h) {
	(void)pattern;
	return hal_dma_copy2d(d, ds, NULL, 0, w, h);
}

void hal_dcache_clean(const void *addr, size_t len) {
	(void)addr;
	(void)len;
	cache_calls++;
}

void hal_dcache_invalidate(void *addr, size_t len) {
	hal_dcache_clean(addr, len);
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
	locks++;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

int main(void) {
	CHECK_INT(blit_init(), 0);
	/* Two rows, two pixels each, with a stride of eight. */
	paged = (uintptr_t)&src[9];
	CHECK_INT(blit_copy16(dst, 8, src, 8, 2, 2), -EFAULT);
	paged = (uintptr_t)&dst[9];
	CHECK_INT(blit_copy16(dst, 8, src, 8, 2, 2), -EFAULT);
	CHECK_INT(blit_fill16(dst, 8, 0, 2, 2), -EFAULT);
	CHECK_INT(blit_copy16(dst, 8, src, -1, 2, 2), -EINVAL);
	CHECK_INT(blit_fill16(NULL, 8, 0, 2, 2), -EINVAL);
	/* A three-row span can wrap a 32-bit byte count back to one row. */
	paged = 0;
	CHECK_INT(blit_copy16(dst, 8, src, 1 << 30, 2, 3), -EINVAL);
	CHECK_INT(blit_copy16(dst, 1 << 30, src, 8, 2, 3), -EINVAL);
	CHECK_INT(blit_fill16(dst, 1 << 30, 0, 2, 3), -EINVAL);
	CHECK_INT(blit_fill16((uint16_t *)(UINTPTR_MAX - 1), 8, 0, 2, 2), -EINVAL);
	CHECK_INT(dma_calls, 0);
	CHECK_INT(cache_calls, 0);
	CHECK_INT(locks, 0);

	paged = (uintptr_t)&dst[10];
	CHECK_INT(blit_copy16(dst, 8, src, 8, 2, 2), -EIO);
	CHECK_INT(blit_fill16(dst, 8, 0, 2, 2), -EIO);
	CHECK_INT(dma_calls, 2);
	CHECK_INT(cache_calls, 3);
	CHECK_INT(locks, 2);
	return check_result("blit");
}
