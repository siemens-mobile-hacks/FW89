/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' BlueMoon transport (hal/src/usart/bt_uart.c) on a register file that records the
 * writes: the stocks' own, in their order (doc/hw/bluetooth-stock.md, "BlueMoon start"; the stocks are
 * compared by tools/re/stock_bluetooth.py). */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#define FW89_REGS_PMB8875
#include <hal/bluetooth.h>
#include <hal/boot.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include <pmb887x.h>

enum { CLC, CON, BG, FDV, WHBCON, FCCON, RXFCON, TXFCON, RXD, TXD, RTS, CTS, WAKEUP, IRDA, CLK32, RESET, REGS };

static const struct {
	uint32_t addr;
	const char *name;
} regs[] = {
	{USART1 + 0x00, "CLC"}, {USART1 + 0x10, "CON"}, {USART1 + 0x14, "BG"}, {USART1 + 0x18, "FDV"},
	{USART1 + 0x50, "WHBCON"}, {USART1 + 0x5c, "FCCON"}, {USART1 + 0x40, "RXFCON"},
	{USART1 + 0x44, "TXFCON"}, {0xf4300060, "RXD"}, {0xf4300064, "TXD"}, {0xf4300068, "RTS"},
	{0xf430006c, "CTS"}, {0xf43000c4, "WAKEUP"}, {0xf4300104, "IRDA_SD"},
};
_Static_assert(sizeof(regs) / sizeof(regs[0]) == CLK32, "a name for each register");

static uint32_t uart[64], gpio[128], cgu_con2, last[REGS], now;
static char trace[2048];
static uint32_t held_us, released_us;
static bool fail_release;
static hal_irq_handler_t rx_handler;
static unsigned rx_left;
static uint32_t rx_byte;

static volatile uint32_t *cell(uint32_t addr) {
	if (addr == CGU_BASE + 0xAC)
		return &cgu_con2;
	if (addr >= GPIO_BASE + 0x20 && addr < GPIO_BASE + 0x20 + sizeof(gpio))
		return &gpio[(addr - GPIO_BASE - 0x20) / 4];
	assert(addr >= USART1 && addr < USART1 + sizeof(uart));
	return &uart[(addr - USART1) / 4];
}

static void note(const char *name, uint32_t value) {
	size_t n = strlen(trace);
	snprintf(trace + n, sizeof(trace) - n, "%s%s=%X", n ? " " : "", name, (unsigned)value);
}

/* The writes since the last access went through the pointers the driver got. */
static void settle(void) {
	uint32_t clk32 = !!(cgu_con2 & CGU_CON2_CLK32K_EN);
	if (clk32 != last[CLK32])
		note("CLK32", last[CLK32] = clk32);
	for (unsigned i = 0; i < CLK32; i++) {
		volatile uint32_t *r = cell(regs[i].addr);
		if (*r == last[i])
			continue;
		note(regs[i].name, *r);
		if (i == RXFCON || i == TXFCON)
			*r &= ~2u; /* the flush bits clear themselves */
		if (i == WHBCON)
			*r = 0;
		last[i] = *r;
	}
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr == USART1 + 0x24) {
		assert(rx_left);
		uart[0x48 / 4] = --rx_left;
		return &rx_byte;
	}
	return cell(addr);
}

const struct fw89_board *fw89_board(void) {
	static const struct fw89_board phone = {.bluetooth = FW89_BT_BLUEMOON};
	return &phone;
}

int hal_sgold_pmic_bluetooth(bool run) {
	settle();
	if (run && fail_release)
		return -EIO;
	note("RESET", run ? 6 : 2);
	*(run ? &released_us : &held_us) = now;
	return 0;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	assert(pin == GPIO_DSPIN0 && config == HAL_GPIO_OUT_ALT(1));
}

void hal_log(enum hal_log_level level, const char *fmt, ...) { (void)level; (void)fmt; }
uint32_t hal_stm_us(void) { return now; }
void hal_udelay(uint32_t us) { now += us; }
void hal_msleep(uint32_t ms) { settle(); now += ms * 1000u; }
uint32_t hal_clock_fpi1_hz(void) { return 52000000; }
void hal_sem_init(hal_sem_t *s, unsigned value) { s->opaque[0] = value; }
void hal_sem_destroy(hal_sem_t *s) { (void)s; }
void hal_sem_post(hal_sem_t *s) { s->opaque[0]++; }
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	if (!s->opaque[0]) {
		now += ms * 1000u;
		return false;
	}
	s->opaque[0]--;
	return true;
}
int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	if (irq == VIC_USART1_RX_IRQ)
		rx_handler = handler;
	return 0;
}
int hal_irq_set_prio(int irq, int prio) { (void)irq; (void)prio; return 0; }
void hal_irq_enable(int irq) { (void)irq; }
void hal_irq_disable(int irq) { (void)irq; }
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t flags) { (void)flags; }
int hal_pmic_read(uint8_t reg, uint8_t *value) { (void)reg; (void)value; return -EIO; }
int hal_exti_attach(unsigned int line, enum hal_exti_edge edge, int prio, hal_exti_handler_t handler, void *arg) {
	(void)line; (void)edge; (void)prio; (void)handler; (void)arg;
	assert(!"no wake-up line of a sleeping controller here");
	return -ENODEV;
}
void hal_exti_detach(unsigned int line) { (void)line; assert(0); }
void hal_exti_enable(unsigned int line) { (void)line; assert(0); }
void hal_exti_disable(unsigned int line) { (void)line; assert(0); }
bool hal_exti_pending(unsigned int line) { (void)line; return false; }

static void expect(const char *want) {
	settle();
	if (strcmp(trace, want)) {
		fprintf(stderr, "got  %s\nwant %s\n", trace, want);
		assert(!"another sequence");
	}
	trace[0] = 0;
}

/* CON's 80 is FW89's own overrun check, the last RXFCON and WHBCON its flush after the release. */
#define OPEN  "CLK32=1 CLC=200 RXD=201 TXD=210 CTS=201 RTS=210 IRDA_SD=4710 WHBCON=20 CON=8881 RXFCON=103 " \
              "TXFCON=103 BG=9 FDV=16B FCCON=613 WAKEUP=500 RESET=2"
#define CLOSE "CLK32=0 CON=0 WHBCON=710 FCCON=0 RXFCON=103 TXFCON=103 IRDA_SD=700 CLC=0 RESET=2"

int main(void) {
	assert(hal_bt_open() == 0);
	expect(OPEN " RESET=6 RXFCON=103 WHBCON=400");
	assert(released_us - held_us >= 11000 && released_us - held_us <= 15000); /* the stocks: 11–13.8 ms */

	rx_byte = 4;
	uart[0x48 / 4] = rx_left = 1;
	rx_handler(VIC_USART1_RX_IRQ, NULL);
	uint8_t b[4];
	assert(hal_bt_read(b, sizeof(b)) == 1 && b[0] == 4);
	expect("");

	assert(hal_bt_set_baud(460800) == 0);
	expect("BG=2 FDV=1B3");
	assert(hal_bt_set_baud(921600) == -ERANGE);
	expect("");
	hal_bt_close();
	expect(CLOSE);

	/* A PMIC that doesn't answer leaves nothing on. The UART's pins and the wake-up line are as before. */
	fail_release = true;
	assert(hal_bt_open() == -EIO);
	expect("CLK32=1 CLC=200 IRDA_SD=4710 WHBCON=20 CON=8881 RXFCON=103 TXFCON=103 BG=9 FDV=16B FCCON=613 "
	       "RESET=2 " CLOSE);
	puts("PASS SGOLD Bluetooth transport");
	return 0;
}
