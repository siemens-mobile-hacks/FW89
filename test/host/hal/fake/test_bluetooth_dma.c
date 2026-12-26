/* SPDX-License-Identifier: MIT */
/* USART1's DMA transmitter (hal/src/usart/bt_uart.c, hal/src/dma/dma.c) on a model of the USART's
 * FIFO, CTS and PL080 channel 3 that records the line: whatever fails, no byte is lost or sent
 * twice. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/bluetooth.h>
#include <hal/dma.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

#define CH      3u
#define BYTE_US 6u /* 1625000 baud */
#define EMPTY   0xFFFFFFFFu
#define SIZE    620u
#define COMMAND 259u /* the longest HCI command: 255 bytes of parameters */

enum { TXB = 0x20, FSTAT = 0x48, FCSTAT = 0x60, IMSC = 0x64, DMAE = 0x78 };
enum { TC_CLEAR = 0x08, ERR_CLEAR = 0x10, RAW_TC = 0x14, RAW_ERR = 0x18, EN_CHAN = 0x1C };
enum { SRC = 0x100 + CH * 0x20, CONTROL = SRC + 0x0C, CONFIG = SRC + 0x10 };

static uint32_t gpio[128], uart[64], dmac[128], cgu_con2, dmars, now;
static uint8_t fifo[8], wire[4096], frame[1024];
static unsigned level, on_wire, masked, prefetched;
static hal_irq_handler_t tx_handler, dma_handler;
static bool dma_request, power;

/* What goes wrong, at a byte of the DMA's or after so many on the line. */
static struct {
	bool dead, no_irq, skewed;
	unsigned error_at, card_at, cts_at, cts_us;
} fail;
static uint32_t cts_on;
static unsigned dma_bytes, tx_irqs, works, stopped, without;
static bool card_got;

#define U(offset) uart[(offset) / 4]
#define D(offset) dmac[(offset) / 4]

/* Applies the last write, which went through the pointer the driver got. */
static void settle(void) {
	if (U(TXB) != EMPTY) {
		assert(level < sizeof(fifo)); /* a byte into a full FIFO is lost */
		fifo[level++] = (uint8_t)U(TXB);
		U(TXB) = EMPTY;
	}
	if (D(TC_CLEAR) & BIT(CH))
		dma_request = false;
	D(RAW_TC) &= ~D(TC_CLEAR);
	D(RAW_ERR) &= ~D(ERR_CLEAR);
	D(TC_CLEAR) = D(ERR_CLEAR) = 0;
	D(EN_CHAN) = D(CONFIG) & DMAC_CH_CONFIG_ENABLE ? BIT(CH) : 0;
	if (!D(EN_CHAN)) {
		if (fail.skewed && prefetched)
			D(CONTROL) -= 1;
		prefetched = 0;
	}
	U(FSTAT) = level << USART_FSTAT_TXFFL_SHIFT;
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr == CGU_BASE + 0xAC)
		return &cgu_con2;
	if (addr == SCU_BASE + 0x84)
		return &dmars;
	if (addr >= DMAC_BASE && addr < DMAC_BASE + sizeof(dmac))
		return &dmac[(addr - DMAC_BASE) / 4];
	if (addr >= GPIO_BASE + 0x20 && addr < GPIO_BASE + 0x20 + sizeof(gpio))
		return &gpio[(addr - GPIO_BASE - 0x20) / 4];
	assert(addr >= USART1 && addr < USART1 + sizeof(uart));
	return &uart[(addr - USART1) / 4];
}

static bool cts(void) {
	if (fail.cts_us && on_wire >= fail.cts_at) {
		cts_on = now + fail.cts_us;
		fail.cts_us = 0;
	}
	bool on = power && (int32_t)(now - cts_on) >= 0;
	U(FCSTAT) = on ? USART_FCSTAT_CTS : 0;
	return on;
}

/* One granted request: a byte from the frame into the FIFO, the channel's own FIFO kept full. */
static void dma_step(void) {
	uint32_t left = D(CONTROL) & DMAC_CH_CONTROL_TRANSFER_SIZE;
	if (!(D(CONFIG) & DMAC_CH_CONFIG_ENABLE) || !left)
		return;
	uint32_t done = D(SRC) - (uint32_t)(uintptr_t)frame - prefetched;
	prefetched = left < 16 ? left : 16;
	D(SRC) = (uint32_t)(uintptr_t)frame + done + prefetched;
	/* The first request may be an old one, whatever the FIFO holds by now. */
	if (!(U(DMAE) & USART_DMAE_TX) || fail.dead || (level > 2 && done))
		return;
	assert(!(dmars & BIT(USART1_DMA_TX_REQUEST))); /* else these are the card's requests */
	if (fail.error_at && dma_bytes == fail.error_at) {
		D(CONFIG) &= ~DMAC_CH_CONFIG_ENABLE;
		D(RAW_ERR) |= BIT(CH);
		fail.error_at = 0;
		return;
	}
	assert(level < sizeof(fifo));
	fifo[level++] = frame[done];
	dma_bytes++;
	prefetched--;
	D(CONTROL)--;
	if (left == 1) {
		D(CONFIG) &= ~DMAC_CH_CONFIG_ENABLE;
		D(RAW_TC) |= BIT(CH);
		dma_request = !fail.no_irq;
	}
}

static void run(uint32_t us) {
	for (uint32_t end = now + us; (int32_t)(end - now) > 0; now += BYTE_US) {
		settle();
		dma_step();
		if (cts() && level) {
			wire[on_wire++] = fifo[0];
			memmove(fifo, fifo + 1, --level);
		}
		settle();
		if (fail.card_at && dma_bytes == fail.card_at) {
			/* The card's thread: it waits here while the frame goes on. */
			fail.card_at = 0;
			card_got = hal_dma_card_rx_take();
			assert(!card_got || !(D(CONFIG) & DMAC_CH_CONFIG_ENABLE));
		}
		if (masked)
			continue;
		if (dma_request && dma_handler)
			dma_handler(VIC_DMAC_CH3_IRQ, NULL);
		settle();
		if ((U(IMSC) & USART_IMSC_TX) && level <= 2) {
			tx_irqs++;
			tx_handler(VIC_USART1_TX_IRQ, NULL);
		}
	}
}

void hal_sem_init(hal_sem_t *s, unsigned value) {
	s->opaque[0] = (uint8_t)value;
}

void hal_sem_destroy(hal_sem_t *s) {
	(void)s;
}

void hal_sem_post(hal_sem_t *s) {
	s->opaque[0]++;
}

void hal_sem_wait(hal_sem_t *s) {
	(void)s;
	assert(false);
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	for (uint32_t end = now + ms * 1000u; !s->opaque[0]; run(BYTE_US))
		if ((int32_t)(end - now) <= 0)
			return false;
	s->opaque[0]--;
	return true;
}

void hal_log(enum hal_log_level level_, const char *fmt, ...) {
	(void)level_;
	works += strstr(fmt, "tx dma works") != NULL;
	stopped += strstr(fmt, "tx dma stopped") != NULL;
	without += strstr(fmt, "tx without dma") != NULL;
}

uint32_t hal_stm_us(void) {
	return now;
}

void hal_udelay(uint32_t us) {
	run(us);
}

void hal_msleep(uint32_t ms) {
	run(ms * 1000u);
}

uint32_t hal_clock_fpi1_hz(void) {
	return 52000000;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	assert(reg == D1094XX_OUTPORT_CONTROL);
	power = value == 6;
	return 0;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	assert(reg == D1094XX_OUTPORT_CONTROL);
	*value = 0;
	return 0;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	gpio[pin] = config;
}

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	assert(!arg);
	if (irq == VIC_USART1_TX_IRQ)
		tx_handler = handler;
	else if (irq == VIC_DMAC_CH3_IRQ)
		dma_handler = handler;
	else
		assert(irq == VIC_USART1_RX_IRQ);
	return 0;
}

int hal_irq_set_prio(int irq, int prio) {
	assert(irq == VIC_DMAC_CH3_IRQ && prio == HAL_IRQ_PRIO_DEFAULT);
	return 0;
}

void hal_irq_enable(int irq) {
	(void)irq;
}

void hal_irq_disable(int irq) {
	(void)irq;
}

int hal_exti_attach(unsigned int line, enum hal_exti_edge edge, int prio, hal_exti_handler_t handler,
        void *arg) {
	(void)line;
	(void)edge;
	(void)prio;
	(void)handler;
	(void)arg;
	return 0;
}

void hal_exti_detach(unsigned int line) {
	(void)line;
}

void hal_exti_enable(unsigned int line) {
	(void)line;
}

void hal_exti_disable(unsigned int line) {
	(void)line;
}

bool hal_exti_pending(unsigned int line) {
	(void)line;
	return false;
}

hal_irqstate_t hal_irq_save(void) {
	return masked++;
}

void hal_irq_restore(hal_irqstate_t flags) {
	masked = flags;
}

void hal_dcache_clean(const void *addr, size_t len) {
	(void)addr;
	(void)len;
}

bool hal_dma_reachable(const void *addr, size_t len) {
	(void)len;
	return addr != NULL;
}

/* The return value; the bytes that went by DMA are in dma_bytes, the line's checked. */
static int send(size_t size, bool use_irq) {
	static uint8_t next;
	for (size_t i = 0; i < size; i++)
		frame[i] = (uint8_t)(next += 7);
	on_wire = dma_bytes = tx_irqs = 0;
	int rc = hal_bt_write(frame, size, use_irq);
	if (!rc) {
		run(1000);
		assert(on_wire == size && !memcmp(wire, frame, size));
	}
	assert(!(D(CONFIG) & DMAC_CH_CONFIG_ENABLE) && !U(DMAE) && !masked);
	memset(&fail, 0, sizeof(fail));
	return rc;
}

static void reopen(void) {
	hal_bt_close();
	level = 0;
	U(TXB) = EMPTY;
	cts_on = now;
	assert(hal_bt_open() == 0);
	works = stopped = without = 0;
}

int main(void) {
	fw89_board_set(&fw89_boards[0]);
	U(TXB) = EMPTY;
	assert(hal_bt_open() == 0 && !without);

	/* A frame costs one interrupt; the first is logged. */
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && !tx_irqs && works == 1);
	assert(send(sizeof(frame), true) == 0 && dma_bytes == sizeof(frame) && works == 1);
	assert(send(63, true) == 0 && !dma_bytes && tx_irqs);
	assert(send(64, true) == 0 && dma_bytes == 64);
	assert(send(SIZE, false) == 0 && !dma_bytes && !tx_irqs);

	/* A frame right after one whose last bytes still fill the FIFO. */
	for (unsigned i = 40; i < 60; i++) {
		on_wire = 0;
		assert(hal_bt_write(frame, i, true) == 0 && hal_bt_write(frame, SIZE, true) == 0);
		run(1000);
		assert(on_wire == i + SIZE && !memcmp(wire, frame, i) && !memcmp(wire + i, frame, SIZE));
	}

	/* CTS off for less than the limit, in the frame and before it, is no error. */
	fail.cts_at = 300;
	fail.cts_us = 240000;
	uint32_t t = now;
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && now - t > 240000 && !stopped);
	fail.cts_us = 240000;
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && !stopped);
	fail.cts_us = 240000;
	assert(send(40, true) == 0 && !dma_bytes && tx_irqs);
	fail.cts_us = 240000;
	assert(send(40, true) == 0 && tx_irqs); /* it didn't give up the interrupts */

	/* For longer it is, as without DMA, and DMA isn't blamed. */
	fail.cts_at = 300;
	fail.cts_us = 2000000;
	t = now;
	assert(send(SIZE, true) == -EIO && now - t < 400000);
	assert(hal_bt_read(wire, 1) == -EIO);
	reopen();
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && works == 1);
	fail.cts_us = 2000000;
	t = now;
	assert(send(40, true) == -EIO && now - t < 400000);
	reopen();

	/* No request ever, a bus error at any byte, no interrupt at the end: the interrupts finish the
	 * frame and DMA stays off until the next open. */
	fail.dead = true;
	assert(send(SIZE, true) == 0 && !dma_bytes && tx_irqs && stopped == 1);
	assert(send(SIZE, true) == 0 && !dma_bytes && stopped == 1);
	reopen();
	for (unsigned at = 1; at < SIZE; at++) {
		fail.error_at = at;
		assert(send(SIZE, true) == 0 && dma_bytes == at && stopped == 1);
		assert(at % 100 || (send(SIZE, true) == 0 && !dma_bytes));
		reopen();
	}
	for (unsigned at = 1; at < COMMAND; at++) {
		fail.error_at = at;
		assert(send(COMMAND, true) == 0 && dma_bytes == at && stopped == 1);
		reopen();
	}
	fail.no_irq = true;
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && stopped == 1);
	assert(send(SIZE, true) == 0 && !dma_bytes);
	reopen();
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE);

	/* The card has the request line: interrupts. It wants it during a frame: it waits. */
	assert(hal_dma_card_rx_take() && (dmars & BIT(MCI_DMA_RX_REQUEST)));
	assert(send(SIZE, true) == 0 && !dma_bytes && tx_irqs && !stopped);
	hal_dma_card_rx_give();
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE);
	fail.card_at = 200;
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE && card_got && !stopped);
	assert(dmars & BIT(MCI_DMA_RX_REQUEST));
	assert(send(SIZE, true) == 0 && !dma_bytes);
	hal_dma_card_rx_give();
	assert(send(SIZE, true) == 0 && dma_bytes == SIZE);

	/* A controller that hangs then gives the line back too. */
	fail.card_at = 200;
	fail.cts_at = 100;
	fail.cts_us = 2000000;
	card_got = false;
	assert(send(SIZE, true) == -EIO);
	reopen();

	/* A channel somebody else runs. */
	hal_bt_close();
	D(CONFIG) = DMAC_CH_CONFIG_ENABLE;
	assert(hal_bt_open() == 0 && without == 1);
	D(CONFIG) = 0;
	assert(send(SIZE, true) == 0 && !dma_bytes && tx_irqs);
	reopen();

	/* A count that can't be right fails the stream, and DMA isn't tried again. */
	fail.dead = fail.skewed = true;
	assert(send(SIZE, true) == -EIO && stopped == 1);
	hal_bt_close();
	without = 0;
	assert(hal_bt_open() == 0 && without == 1);
	assert(send(SIZE, true) == 0 && !dma_bytes && tx_irqs);
	hal_bt_close();
	puts("PASS");
	return 0;
}
