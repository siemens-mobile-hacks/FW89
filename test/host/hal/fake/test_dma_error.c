/* SPDX-License-Identifier: MIT */
/* The DMA channels' common error interrupt (hal/src/dma/dma.c, doc/hw/dma.md): FW89's own
 * transfer ends with -EIO at once, another channel's error stays visible to its driver. And the
 * halt around a change of the memory's clock. On both chips. */
#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#define OWN 7
#else
#define OWN 2
#endif
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include <hal/dma.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../../lib/check.h"

static uint32_t dmac[128], scu[64], other, active_reads;
#ifdef FW89_REGS_PMB8875
static uint32_t resets;
#endif
static hal_irq_handler_t error_handler;
static unsigned logs;
static int status = 1;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	uint32_t at = addr - DMAC_BASE;

#ifdef FW89_REGS_PMB8875
	if (addr == SCU_BASE + 0x18)
		resets = resets * 2 + (scu[0x18 / 4] >> 11 & 1);
#endif
	if (addr - SCU_BASE < sizeof(scu))
		return &scu[(addr - SCU_BASE) / 4];
	/* Channel 1 sends what it has read, channel 3 never does. */
	if (addr == DMAC_BASE + 0x130 && dmac[0x130 / 4] & DMAC_CH_CONFIG_HALT && ++active_reads == 6)
		dmac[0x130 / 4] &= ~DMAC_CH_CONFIG_ACTIVE;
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
#ifdef FW89_REGS_PMB8875
	/* The stock's reset: a set and a clear, before the enable. */
	CHECK(resets == 1 && !(scu[0x18 / 4] & SCU_RST_REQ_DMA1));
#endif
	CHECK(DMAC_CONFIG == DMAC_CONFIG_ENABLE);

	CHECK_INT(hal_dma_copy2d_async(to, 16, from, 16, 16, 2, done, NULL), 0);
	CHECK(hal_dma_busy());
	DMAC_ERR_CLEAR = 0;
	raise(OWN);
	CHECK(status == -EIO && !hal_dma_busy() && logs == 1);
	CHECK(DMAC_ERR_CLEAR == BIT(OWN) && DMAC_CH_CONFIG(OWN) == 0);

	/* The card's channel: its driver polls the raw status, which must stay. */
	status = 1;
	DMAC_ERR_CLEAR = 0;
	DMAC_CH_CONFIG(0) = DMAC_CH_CONFIG_INT_MASK_ERR | DMAC_CH_CONFIG_INT_MASK_TC;
	raise(0);
	CHECK(status == 1 && logs == 2 && DMAC_ERR_CLEAR == 0);
	CHECK(DMAC_CH_CONFIG(0) == DMAC_CH_CONFIG_INT_MASK_TC);

	uint32_t running = DMAC_CH_CONFIG_ENABLE | DMAC_CH_CONFIG_ACTIVE;
	DMAC_CH_CONFIG(1) = DMAC_CH_CONFIG(3) = running;
	CHECK_INT(hal_dma_halt(), BIT(1));
	CHECK(DMAC_CH_CONFIG(1) == (DMAC_CH_CONFIG_ENABLE | DMAC_CH_CONFIG_HALT));
	CHECK(!(DMAC_CH_CONFIG(3) & DMAC_CH_CONFIG_ENABLE));
	hal_dma_resume(BIT(1));
	CHECK(DMAC_CH_CONFIG(1) == DMAC_CH_CONFIG_ENABLE && !(DMAC_CH_CONFIG(0) & DMAC_CH_CONFIG_HALT));
	return check_result("test_dma_error");
}
