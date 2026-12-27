/* SPDX-License-Identifier: MIT */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/dma.h>
#include <hal/os.h>
#include <hal/stm.h>
#include "sgold_pixels.h"

#define CHANNEL       1
#define ITEM_WORDS    4080u /* the stock's largest descriptor */
#define SMALL_BYTES   256u  /* below it, 16-bit items only */
#define MAX_BYTES     (132u * 176u * 2u)
#define TIMEOUT_MS    100u  /* the slowest full frame takes 42 */
#define ZEROS         2     /* the channel that sends while channel 1 receives (doc/hw/dma.md) */
#define SDRAM         0xA8000000u
#define FIFO_ON       (DIF_TXFCON_TXFEN | 1u << DIF_TXFCON_TXFITL_SHIFT)

#define CONTROL_16 (1u << DMAC_CH_CONTROL_PROTECTION_SHIFT | DMAC_CH_CONTROL_SI | \
	DMAC_CH_CONTROL_D_WIDTH_WORD | DMAC_CH_CONTROL_S_WIDTH_WORD | DMAC_CH_CONTROL_SB_SIZE_SZ_4)
#define CONTROL_32 ((CONTROL_16 & ~DMAC_CH_CONTROL_S_WIDTH) | DMAC_CH_CONTROL_S_WIDTH_DWORD)
#define CONFIG     (DMAC_CH_CONFIG_INT_MASK_TC | DMAC_CH_CONFIG_INT_MASK_ERR | \
	DMAC_CH_CONFIG_FLOW_CTRL_MEM2PER | DIF_DMA_TX_REQUEST << DMAC_CH_CONFIG_DST_PERIPH_SHIFT)
_Static_assert(CONTROL_32 == 0x14281000 && CONFIG == 0xC900, "the stocks' values");

struct item {
	uint32_t from, to, next, control;
};
/* A head and a tail of 16 bits and the frame's words between them. */
static struct item items[2 + (MAX_BYTES / 4 + ITEM_WORDS - 1) / ITEM_WORDS]
        __attribute__((aligned(HAL_DCACHE_LINE)));

static struct {
	bool ready;
	volatile bool busy, waited;
	int status;
	sgold_pixels_close_fn close;
	hal_dif_done_fn done;
	void *arg;
	hal_sem_t ended;
} transfer;

bool sgold_dif_idle(void) {
	uint32_t start = hal_stm_us();
	for (;;) {
		bool late = hal_stm_us() - start >= 2000;
		if (!(DIF_CON & DIF_CON_BSY))
			return true;
		if (late)
			return false;
	}
}

static __attribute__((noinline)) bool wait_fifo(void) {
	uint32_t start = hal_stm_us();
	for (;;) {
		bool late = hal_stm_us() - start >= 2000;
		if (!(DIF_FSTAT & DIF_FSTAT_TXFFL))
			return true;
		if (late)
			return false;
	}
}

static inline __attribute__((always_inline)) bool fifo_empty(void) {
	for (unsigned i = 0; i < 32; i++)
		if (!(DIF_FSTAT & DIF_FSTAT_TXFFL))
			return true;
	return wait_fifo();
}

static bool drained(void) {
	return fifo_empty() && sgold_dif_idle();
}

/* Each word is queued while the one before it shifts out, so the wire doesn't idle between words
 * while the CPU polls BSY; at 26 MHz that idling doubled a frame's time. */
bool sgold_pixels_rows(const uint16_t *px, unsigned stride, unsigned w, unsigned h) {
	for (unsigned row = 0; row < h; row++, px += stride)
		for (unsigned col = 0; col < w; col++) {
			if (!fifo_empty())
				return false;
			DIF_TB = px[col];
		}
	return drained();
}

static uint32_t *add(unsigned *count, uint32_t from, uint32_t control, uint32_t n) {
	struct item *i = &items[(*count)++];
	*i = (struct item){from, (uint32_t)(uintptr_t)&DIF_TB, 0, control | n};
	if (*count > 1)
		i[-1].next = (uint32_t)(uintptr_t)i;
	return &i->control;
}

/* The stock's split (fact D4). */
static void build(const uint16_t *px, size_t n) {
	uint32_t at = (uint32_t)(uintptr_t)px, bytes = (uint32_t)n * 2, *last = NULL;
	unsigned count = 0;

	if (bytes < SMALL_BYTES) {
		last = add(&count, at, CONTROL_16, bytes / 2);
	} else {
		if (at & 3) {
			add(&count, at, CONTROL_16, 1);
			at += 2;
			bytes -= 2;
		}
		for (uint32_t words = bytes / 4, k; words; words -= k, at += k * 4) {
			k = words < ITEM_WORDS ? words : ITEM_WORDS;
			last = add(&count, at, CONTROL_32, k);
		}
		if (bytes & 2)
			last = add(&count, at, CONTROL_16, 1);
	}
	*last |= DMAC_CH_CONTROL_I;
	hal_dcache_clean(items, count * sizeof(items[0]));
}

static void start(void) {
	DIF_TXFCON = FIFO_ON;
	DMAC_CH_SRC_ADDR(CHANNEL) = items[0].from;
	DMAC_CH_DST_ADDR(CHANNEL) = items[0].to;
	DMAC_CH_LLI(CHANNEL) = items[0].next;
	DMAC_CH_CONTROL(CHANNEL) = items[0].control;
	DMAC_CH_CONFIG(CHANNEL) = CONFIG;
	DIF_DMAE = DIF_DMAE_TX;
	DIF_ISR = DIF_ISR_TX;
	DMAC_CH_CONFIG(CHANNEL) |= DMAC_CH_CONFIG_ENABLE;
}

static void end(int status) {
	hal_dif_done_fn done = transfer.done;

	transfer.close();
	transfer.status = status;
	transfer.busy = false;
	if (done)
		done(status, transfer.arg);
	if (transfer.waited) {
		transfer.waited = false;
		hal_sem_post(&transfer.ended);
	}
}

static void on_end(int irq, void *arg) {
	(void)irq;
	(void)arg;
	DMAC_TC_CLEAR = BIT(CHANNEL);
	if (transfer.busy)
		end(drained() ? 0 : -ETIMEDOUT);
}

/* The stock's abort (fact D7), and nothing of the frame left in the FIFO. */
static void stop(void) {
	DMAC_CH_CONFIG(CHANNEL) &= ~DMAC_CH_CONFIG_ENABLE;
	DMAC_CH_CONFIG(CHANNEL) &= ~DMAC_CH_CONFIG_HALT;
	DMAC_CH_CONFIG(ZEROS) &= ~DMAC_CH_CONFIG_ENABLE;
	DMAC_TC_CLEAR = BIT(CHANNEL);
	DMAC_ERR_CLEAR = BIT(CHANNEL);
	DIF_DMAE = 0;
	DIF_TXFCON = FIFO_ON | DIF_TXFCON_TXFLU;
	DIF_TXFCON = FIFO_ON;
	sgold_dif_idle();
}

static void log_stuck(void) {
	hal_log(HAL_LOG_ERR,
	        "display: DMA timeout: ch1 config %08lx control %08lx from %08lx next %08lx; raw tc %02lx err "
	        "%02lx enabled %02lx config %lx",
	        (unsigned long)DMAC_CH_CONFIG(CHANNEL), (unsigned long)DMAC_CH_CONTROL(CHANNEL),
	        (unsigned long)DMAC_CH_SRC_ADDR(CHANNEL), (unsigned long)DMAC_CH_LLI(CHANNEL),
	        (unsigned long)DMAC_RAW_TC_STATUS, (unsigned long)DMAC_RAW_ERR_STATUS,
	        (unsigned long)DMAC_EN_CHAN, (unsigned long)DMAC_CONFIG);
	hal_log(HAL_LOG_ERR,
	        "display: DMA timeout: dif con %08lx br %lx txfcon %lx fstat %lx ris %lx dmae %lx rst %lx",
	        (unsigned long)DIF_CON, (unsigned long)DIF_BR, (unsigned long)DIF_TXFCON,
	        (unsigned long)DIF_FSTAT, (unsigned long)DIF_RIS, (unsigned long)DIF_DMAE,
	        (unsigned long)SCU_RST_REQ);
}

static bool cancel(bool tell) {
	if (transfer.busy)
		log_stuck();
	hal_irqstate_t state = hal_irq_save();
	bool pending = transfer.busy;
	if (pending) {
		stop();
		if (!tell)
			transfer.done = NULL;
		end(-ETIMEDOUT);
	}
	hal_irq_restore(state);
	return pending;
}

bool sgold_pixels_cancel(void) {
	return cancel(false);
}

void sgold_pixels_wait(void) {
	while (transfer.busy) {
		hal_irqstate_t state = hal_irq_save();
		bool wait = transfer.waited = transfer.busy;
		hal_irq_restore(state);
		if (wait && !hal_sem_timedwait(&transfer.ended, TIMEOUT_MS))
			cancel(true);
	}
}

/* --- Receiving, as the stocks read the bridge (doc/hw/sgold-camera-s1d13716.md "Transport") ------ */

#define RECEIVE_CONTROL (1u << DMAC_CH_CONTROL_PROTECTION_SHIFT | DMAC_CH_CONTROL_DI)
#define ZEROS_CONTROL   (1u << DMAC_CH_CONTROL_PROTECTION_SHIFT)
#define WIDE            (DMAC_CH_CONTROL_D_WIDTH_WORD | DMAC_CH_CONTROL_S_WIDTH_WORD)
#define RECEIVE_CONFIG  (DMAC_CH_CONFIG_INT_MASK_TC | DMAC_CH_CONFIG_INT_MASK_ERR | \
	DMAC_CH_CONFIG_FLOW_CTRL_PER2MEM | DIF_DMA_RX_REQUEST << DMAC_CH_CONFIG_SRC_PERIPH_SHIFT)
#define ZEROS_CONFIG    (DMAC_CH_CONFIG_FLOW_CTRL_MEM2PER | \
	DIF_DMA_TX_REQUEST << DMAC_CH_CONFIG_DST_PERIPH_SHIFT)
#define RECEIVE_FIFO    (DIF_RXFCON_RXFEN | 1u << DIF_RXFCON_RXFITL_SHIFT)

static void receive_end(void) {
	DIF_DMAE = 0;
	DIF_RXFCON = RECEIVE_FIFO | DIF_RXFCON_RXFLU;
	DIF_RXFCON = 1u << DIF_RXFCON_RXFITL_SHIFT;
}

static void receive(uint32_t to, uint32_t n, bool wide) {
	/* Not const: the flash can't be read while it is programmed. */
	static uint32_t zero __attribute__((aligned(HAL_DCACHE_LINE)));
	uint32_t width = wide ? WIDE : 0;

	hal_dcache_clean(&zero, sizeof(zero));
	transfer.close = receive_end;
	transfer.done = NULL;
	transfer.busy = true;
	DIF_TXFCON = FIFO_ON;
	DIF_RXFCON = RECEIVE_FIFO | DIF_RXFCON_RXFLU;
	DIF_RXFCON = RECEIVE_FIFO;
	DMAC_CH_SRC_ADDR(CHANNEL) = (uint32_t)(uintptr_t)&DIF_RB;
	DMAC_CH_DST_ADDR(CHANNEL) = to;
	DMAC_CH_LLI(CHANNEL) = 0;
	DMAC_CH_CONTROL(CHANNEL) = RECEIVE_CONTROL | width | DMAC_CH_CONTROL_I | n;
	DMAC_CH_CONFIG(CHANNEL) = RECEIVE_CONFIG;
	DMAC_CH_SRC_ADDR(ZEROS) = (uint32_t)(uintptr_t)&zero;
	DMAC_CH_DST_ADDR(ZEROS) = (uint32_t)(uintptr_t)&DIF_TB;
	DMAC_CH_LLI(ZEROS) = 0;
	DMAC_CH_CONTROL(ZEROS) = ZEROS_CONTROL | width | n;
	DMAC_CH_CONFIG(ZEROS) = ZEROS_CONFIG;
	DMAC_CH_CONFIG(CHANNEL) |= DMAC_CH_CONFIG_ENABLE;
	DIF_DMAE = DIF_DMAE_TX | DIF_DMAE_RX;
	DMAC_CH_CONFIG(ZEROS) |= DMAC_CH_CONFIG_ENABLE;
	DIF_ISR = DIF_ISR_TX;
}

bool sgold_dif_receive(void *data, size_t n, bool wide) {
	size_t bytes = wide ? n * 2 : n;
	uint32_t to = (uint32_t)(uintptr_t)data;

	if (!transfer.ready)
		return false;
	hal_dcache_clean(data, bytes);
	while (n) {
		uint32_t part = n < ITEM_WORDS ? (uint32_t)n : ITEM_WORDS;
		receive(to, part, wide);
		sgold_pixels_wait();
		if (transfer.status)
			return false;
		to += wide ? part * 2 : part;
		n -= part;
	}
	hal_dcache_invalidate(data, bytes);
	return true;
}

bool sgold_pixels_init(void) {
	if (transfer.ready)
		return true;
	if (hal_dma_init() < 0 || hal_irq_attach(VIC_DMAC_CH1_IRQ, on_end, NULL) < 0)
		return false;
	hal_sem_init(&transfer.ended, 0);
	hal_irq_set_prio(VIC_DMAC_CH1_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(VIC_DMAC_CH1_IRQ);
	transfer.ready = true;
	return true;
}

/* The flash answers with its status while it is programmed, so pixels in it go by the CPU. */
static bool by_dma(const uint16_t *px, size_t n) {
	uint32_t at = (uint32_t)(uintptr_t)px;
	return transfer.ready && n * 2 <= MAX_BYTES && !(at & 1) && at >= SDRAM &&
	       at - SDRAM + n * 2 <= fw89_board()->ram_size;
}

int sgold_pixels_send(const uint16_t *px, size_t n, sgold_pixels_close_fn close, hal_dif_done_fn done,
        void *arg) {
	if (!by_dma(px, n)) {
		bool ok = sgold_pixels_rows(px, (unsigned)n, (unsigned)n, 1);
		close();
		if (ok && done)
			done(0, arg);
		return ok ? 0 : -ETIMEDOUT;
	}
	hal_dcache_clean(px, n * 2);
	build(px, n);
	transfer.close = close;
	transfer.done = done;
	transfer.arg = arg;
	transfer.busy = true;
	start();
	if (done)
		return 0;
	sgold_pixels_wait();
	return transfer.status;
}
