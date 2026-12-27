/* SPDX-License-Identifier: MIT */
/*
 * PL080 memory-to-memory 2D transfers (hal/dma.h, doc/hw/display.md facts 54-58): the first row
 * is loaded into the channel's registers, each further row is a linked-list item, and only the
 * last item raises the terminal-count interrupt. Both sides on AHB master 1, bursts of 4, as the
 * bsp's validated memory-to-memory tests use them.
 */
#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <errno.h>
#include <stdint.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <pmb887x.h>

/* The stocks' channels for it. */
#ifdef FW89_REGS_PMB8875
#define DMA_CH  7
#define DMA_IRQ VIC_DMAC_CH7_IRQ
#else
#define DMA_CH  2
#define DMA_IRQ VIC_DMAC_CH2_IRQ
#endif
#define DMA_CHANNELS    8u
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

/*
 * The interrupt all channels' errors share (doc/hw/dma.md); a channel's own stays quiet on an
 * error. The other channels' drivers look at DMAC_RAW_ERR_STATUS themselves, so it stays set.
 */
static void error_irq(int irq, void *arg) {
	uint32_t errors = DMAC_ERR_STATUS;

	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++) {
		if (!(errors & BIT(ch)))
			continue;
		hal_log(HAL_LOG_ERR, "dma: error, channel=%u from=%08lx to=%08lx control=%08lx", ch,
		        (unsigned long)DMAC_CH_SRC_ADDR(ch), (unsigned long)DMAC_CH_DST_ADDR(ch),
		        (unsigned long)DMAC_CH_CONTROL(ch));
		if (ch == DMA_CH)
			dma_irq(irq, arg);
		else
			DMAC_CH_CONFIG(ch) &= ~DMAC_CH_CONFIG_INT_MASK_ERR;
	}
}

void hal_dma_stop_all(void) {
	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
		DMAC_CH_CONFIG(ch) = 0;
}

/* A halted channel still sends what it has read (doc/hw/dma.md fact 6): 16 bytes, 20 us at the
 * slowest panel's rate. A channel that keeps them longer isn't served any more. */
#define HALT_POLLS 20000u

uint32_t hal_dma_halt(void) {
	uint32_t halted = 0;
	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++) {
		if (!(DMAC_CH_CONFIG(ch) & DMAC_CH_CONFIG_ENABLE))
			continue;
		DMAC_CH_CONFIG(ch) |= DMAC_CH_CONFIG_HALT;
		halted |= BIT(ch);
	}
	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
		for (unsigned n = 0; halted & BIT(ch) && DMAC_CH_CONFIG(ch) & DMAC_CH_CONFIG_ACTIVE; n++)
			if (n == HALT_POLLS) {
				DMAC_CH_CONFIG(ch) &= ~DMAC_CH_CONFIG_ENABLE;
				halted &= ~BIT(ch);
			}
	return halted;
}

void hal_dma_resume(uint32_t halted) {
	for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
		if (halted & BIT(ch))
			DMAC_CH_CONFIG(ch) &= ~DMAC_CH_CONFIG_HALT;
}

int hal_dma_init(void) {
	if (initialized)
		return 0;
#ifdef FW89_REGS_PMB8875
	/* As every SGOLD stock before its first use (doc/hw/sgold-s66-peripherals.md D3). */
	hal_irqstate_t flags = hal_irq_save();
	SCU_RST_REQ |= SCU_RST_REQ_DMA1;
	SCU_RST_REQ &= ~SCU_RST_REQ_DMA1;
	hal_irq_restore(flags);
#endif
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
	ret = hal_irq_attach(VIC_DMAC_ERR_IRQ, error_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_set_prio(VIC_DMAC_ERR_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(VIC_DMAC_ERR_IRQ);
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

#ifndef FW89_REGS_PMB8875
_Static_assert(MCI_DMA_RX_REQUEST == USART1_DMA_TX_REQUEST, "one line for both");

/* Longer than USART1's driver keeps a frame that doesn't move (hal/src/usart/bt_uart.c). */
#define LINE_WAIT_MS 500u

static struct {
	volatile bool card, usart1;
	bool ready;
	hal_sem_t freed;
} line;

static void line_select(uint32_t select) {
	SCU_DMARS = (SCU_DMARS & ~BIT(MCI_DMA_RX_REQUEST)) | (select << MCI_DMA_RX_REQUEST);
}

bool hal_dma_card_rx_take(void) {
	if (!line.ready) {
		hal_sem_init(&line.freed, 0);
		line.ready = true;
	}
	line.card = true; /* no new frame takes it */
	while (line.usart1 && hal_sem_timedwait(&line.freed, LINE_WAIT_MS))
		;
	hal_irqstate_t flags = hal_irq_save();
	line.card = !line.usart1;
	if (line.card)
		line_select(MCI_DMA_RX_SELECT);
	hal_irq_restore(flags);
	return line.card;
}

void hal_dma_card_rx_give(void) {
	line.card = false;
}

bool hal_dma_usart1_tx_take(void) {
	if (line.card)
		return false;
	line_select(USART1_DMA_TX_SELECT);
	line.usart1 = true;
	return true;
}

void hal_dma_usart1_tx_give(void) {
	line.usart1 = false;
	if (line.card)
		hal_sem_post(&line.freed);
}
#endif
