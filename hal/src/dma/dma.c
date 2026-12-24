/* SPDX-License-Identifier: MIT */
/*
 * PL080 memory-to-memory 2D transfers (hal/dma.h, doc/hw/display.md facts 54-58): the first row
 * is loaded into the channel's registers, each further row is a linked-list item, and only the
 * last item raises the terminal-count interrupt. Both sides on AHB master 1, bursts of 4, as the
 * bsp's validated memory-to-memory tests use them.
 */
#include <errno.h>
#include <stdint.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <pmb887x.h>

#define DMA_CH          2
#define DMA_CHANNELS    8u
#define DMA_IRQ         VIC_DMAC_CH2_IRQ
#define DONE_TIMEOUT_MS 1000u
#define MAX_ITEMS       4095u

struct lli {
	uint32_t src, dst, next, control;
};

static struct lli items[HAL_DMA_MAX_ROWS] __attribute__((aligned(HAL_DCACHE_LINE)));
static uint32_t pattern_word[HAL_DCACHE_LINE / 4] __attribute__((aligned(HAL_DCACHE_LINE)));

static struct {
	volatile bool busy;
	hal_dma_done_fn done;
	void *arg;
} xfer;

static hal_sem_t done_sem;
static int done_status;
static bool initialized;

static void dma_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	bool error = (DMAC_RAW_ERR_STATUS & BIT(DMA_CH)) != 0;

	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	if (!xfer.busy)
		return;
	if (error)
		DMAC_CH_CONFIG(DMA_CH) = 0;
	xfer.busy = false;
	xfer.done(error ? -EIO : 0, xfer.arg);
}

void hal_dma_stop_all(void) {
	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
		DMAC_CH_CONFIG(ch) = 0;
}

int hal_dma_init(void) {
	if (initialized)
		return 0;
	DMAC_CONFIG |= DMAC_CONFIG_ENABLE;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	hal_sem_init(&done_sem, 0);
	int ret = hal_irq_attach(DMA_IRQ, dma_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_set_prio(DMA_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(DMA_IRQ);
	initialized = true;
	return 0;
}

static uint32_t width_of(uintptr_t any) {
	return (any & 3u) == 0 ? 4u : (any & 1u) == 0 ? 2u : 0u;
}

static int start(void *dst, size_t dst_stride, const void *src, size_t src_stride, bool fill,
        size_t row_bytes, size_t rows, hal_dma_done_fn done, void *arg) {
	if (!initialized || done == NULL || rows == 0 || rows > HAL_DMA_MAX_ROWS || row_bytes == 0)
		return -EINVAL;
	uint32_t width = width_of((uintptr_t)dst | (uintptr_t)(fill ? 0 : (uintptr_t)src) |
	                          (uintptr_t)row_bytes | (uintptr_t)dst_stride |
	                          (uintptr_t)(fill ? 0 : src_stride));
	if (width == 0 || row_bytes / width > MAX_ITEMS)
		return -EINVAL;
	if (xfer.busy)
		return -EBUSY;

	uint32_t sizes = width == 4 ? DMAC_CH_CONTROL_S_WIDTH_DWORD | DMAC_CH_CONTROL_D_WIDTH_DWORD
	                            : DMAC_CH_CONTROL_S_WIDTH_WORD | DMAC_CH_CONTROL_D_WIDTH_WORD;
	uint32_t control = (uint32_t)(row_bytes / width) | DMAC_CH_CONTROL_SB_SIZE_SZ_4 |
	                   DMAC_CH_CONTROL_DB_SIZE_SZ_4 | sizes | DMAC_CH_CONTROL_S_AHB1 |
	                   DMAC_CH_CONTROL_D_AHB1 | DMAC_CH_CONTROL_DI |
	                   (fill ? 0u : DMAC_CH_CONTROL_SI) | (1u << DMAC_CH_CONTROL_PROTECTION_SHIFT);
	uintptr_t s = fill ? (uintptr_t)pattern_word : (uintptr_t)src;
	uintptr_t d = (uintptr_t)dst;

	for (size_t r = 0; r < rows; r++) {
		items[r].src = (uint32_t)(s + (fill ? 0 : r * src_stride));
		items[r].dst = (uint32_t)(d + r * dst_stride);
		items[r].next = r + 1 < rows ? (uint32_t)(uintptr_t)&items[r + 1] : 0u;
		items[r].control = control | (r + 1 == rows ? DMAC_CH_CONTROL_I : 0u);
	}
	hal_dcache_clean(items, rows * sizeof(items[0]));
	hal_dcache_clean(pattern_word, sizeof(pattern_word));

	xfer.done = done;
	xfer.arg = arg;
	xfer.busy = true;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	DMAC_CH_SRC_ADDR(DMA_CH) = items[0].src;
	DMAC_CH_DST_ADDR(DMA_CH) = items[0].dst;
	DMAC_CH_LLI(DMA_CH) = items[0].next;
	DMAC_CH_CONTROL(DMA_CH) = items[0].control;
	uint32_t config = DMAC_CH_CONFIG_FLOW_CTRL_MEM2MEM | DMAC_CH_CONFIG_INT_MASK_ERR |
	                  DMAC_CH_CONFIG_INT_MASK_TC;
	DMAC_CH_CONFIG(DMA_CH) = config;
	DMAC_CH_CONFIG(DMA_CH) = config | DMAC_CH_CONFIG_ENABLE;
	return 0;
}

int hal_dma_copy2d_async(void *dst, size_t dst_stride, const void *src, size_t src_stride,
        size_t row_bytes, size_t rows, hal_dma_done_fn done, void *arg) {
	if (src == NULL)
		return -EINVAL;
	return start(dst, dst_stride, src, src_stride, false, row_bytes, rows, done, arg);
}

int hal_dma_fill2d_async(void *dst, size_t dst_stride, uint32_t pattern, size_t row_bytes,
        size_t rows, hal_dma_done_fn done, void *arg) {
	if (xfer.busy)
		return -EBUSY;
	for (unsigned i = 0; i < sizeof(pattern_word) / 4; i++)
		pattern_word[i] = pattern;
	return start(dst, dst_stride, NULL, 0, true, row_bytes, rows, done, arg);
}

static void blocking_done(int status, void *arg) {
	(void)arg;
	done_status = status;
	hal_sem_post(&done_sem);
}

static int wait_done(int ret) {
	if (ret < 0)
		return ret;
	if (hal_sem_timedwait(&done_sem, DONE_TIMEOUT_MS))
		return done_status;
	hal_irqstate_t flags = hal_irq_save();
	bool stuck = xfer.busy;
	if (stuck) {
		DMAC_CH_CONFIG(DMA_CH) = 0;
		xfer.busy = false;
	}
	hal_irq_restore(flags);
	if (!stuck)
		hal_sem_wait(&done_sem);
	return stuck ? -ETIMEDOUT : done_status;
}

int hal_dma_copy2d(void *dst, size_t dst_stride, const void *src, size_t src_stride,
        size_t row_bytes, size_t rows) {
	return wait_done(hal_dma_copy2d_async(
	        dst, dst_stride, src, src_stride, row_bytes, rows, blocking_done, NULL));
}

int hal_dma_fill2d(void *dst, size_t dst_stride, uint32_t pattern, size_t row_bytes, size_t rows) {
	return wait_done(
	        hal_dma_fill2d_async(dst, dst_stride, pattern, row_bytes, rows, blocking_done, NULL));
}

bool hal_dma_busy(void) {
	return xfer.busy;
}
