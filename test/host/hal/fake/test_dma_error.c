/* SPDX-License-Identifier: MIT */
/* The DMA channels' common error interrupt (hal/src/dma/dma.c, doc/hw/dma.md): FW89's own
 * transfer ends with -EIO at once, another channel's error stays visible to its driver. */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../../lib/check.h"

static uint32_t dmac[128], other;
static hal_irq_handler_t error_handler;
static unsigned logs;
static int status = 1;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	uint32_t at = addr - DMAC_BASE;

	return at < sizeof(dmac) ? &dmac[at / 4] : &other;
}

int hal_irq_attach(int irq, hal_irq_handler_t fn, void *arg) {
	(void)arg;
	if (irq == VIC_DMAC_ERR_IRQ)
		error_handler = fn;
	return 0;
}

int hal_irq_set_prio(int irq, int prio) {
	(void)irq;
	(void)prio;
	return 0;
}

void hal_irq_enable(int irq) {
	(void)irq;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

void hal_sem_init(hal_sem_t *sem, unsigned int value) {
	(void)sem;
	(void)value;
}

void hal_sem_post(hal_sem_t *sem) {
	(void)sem;
}

void hal_sem_wait(hal_sem_t *sem) {
	(void)sem;
}

bool hal_sem_timedwait(hal_sem_t *sem, uint32_t ms) {
	(void)sem;
	(void)ms;
	return false;
}

void hal_dcache_clean(const void *p, size_t n) {
	(void)p;
	(void)n;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
	logs++;
}

static void done(int ret, void *arg) {
	(void)arg;
	status = ret;
}

static void raise(unsigned ch) {
	DMAC_RAW_ERR_STATUS = DMAC_ERR_STATUS = BIT(ch);
	error_handler(VIC_DMAC_ERR_IRQ, NULL);
}

int main(void) {
	static uint32_t from[8], to[8];

	CHECK_INT(hal_dma_init(), 0);
	CHECK(error_handler != NULL);

	CHECK_INT(hal_dma_copy2d_async(to, 16, from, 16, 16, 2, done, NULL), 0);
	CHECK(hal_dma_busy());
	DMAC_ERR_CLEAR = 0;
	raise(2);
	CHECK(status == -EIO && !hal_dma_busy() && logs == 1);
	CHECK(DMAC_ERR_CLEAR == BIT(2) && DMAC_CH_CONFIG(2) == 0);

	/* The card's channel: its driver polls the raw status, which must stay. */
	status = 1;
	DMAC_ERR_CLEAR = 0;
	DMAC_CH_CONFIG(0) = DMAC_CH_CONFIG_INT_MASK_ERR | DMAC_CH_CONFIG_INT_MASK_TC;
	raise(0);
	CHECK(status == 1 && logs == 2 && DMAC_ERR_CLEAR == 0);
	CHECK(DMAC_CH_CONFIG(0) == DMAC_CH_CONFIG_INT_MASK_TC);
	return check_result("test_dma_error");
}
