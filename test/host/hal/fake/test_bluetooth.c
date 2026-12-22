/* SPDX-License-Identifier: MIT */
/* BRF6150 transport on a fake EL71/E71/S75/S68 register file, including the platform API. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/boot.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <platform/bluetooth.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

static uint32_t gpio[128], original[128], uart[64], now, byte, cgu_con2;
static unsigned reset, pending;
static uint32_t fpi;
static bool ready, irq_enabled, fail_high;
static hal_irq_handler_t irq_handler, tx_handler;
static bool tx_enabled;
static unsigned tx_irqs;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr == CGU_BASE + 0xAC)
		return &cgu_con2;
	if (addr >= GPIO_BASE + 0x20 && addr < GPIO_BASE + 0x20 + sizeof(gpio))
		return &gpio[(addr - GPIO_BASE - 0x20) / 4];
	assert(addr >= USART1 && addr < USART1 + sizeof(uart));
	if (addr == USART1 + 0x24) {
		assert(pending);
		pending--;
		uart[0x48 / 4] = pending;
		byte++;
		return &byte;
	}
	return &uart[(addr - USART1) / 4];
}

void hal_sem_init(hal_sem_t *s, unsigned value) {
	s->opaque[0] = value;
}

void hal_sem_destroy(hal_sem_t *s) {
	(void)s;
}

void hal_sem_post(hal_sem_t *s) {
	s->opaque[0]++;
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	while (tx_enabled && (USART_IMSC(USART1) & USART_IMSC_TX)) {
		assert(++tx_irqs <= 2);
		tx_handler(VIC_USART1_TX_IRQ, NULL);
	}
	if (!s->opaque[0]) {
		hal_msleep(ms);
		return false;
	}
	s->opaque[0]--;
	return true;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}

uint32_t hal_stm_us(void) {
	return now;
}

void hal_udelay(uint32_t us) {
	now += us;
}

void hal_msleep(uint32_t ms) {
	now += ms * 1000u;
	if (ready && reset == 6 && ms >= 73)
		USART_FCSTAT(USART1) = USART_FCSTAT_CTS;
}

uint32_t hal_clock_fpi1_hz(void) {
	return fpi;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	assert(reg == D1094XX_OUTPORT_CONTROL && (value == 2 || value == 6));
	if (value == 6 && fail_high)
		return -EIO;
	reset = value;
	if (reset == 2)
		USART_FCSTAT(USART1) = 0;
	return 0;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	assert(pin == GPIO_DSPIN0 && config == HAL_GPIO_OUT_ALT(1));
	gpio[pin] = config;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	assert(reg == D1094XX_OUTPORT_CONTROL);
	*value = (uint8_t)reset;
	return 0;
}

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	if (irq == VIC_USART1_TX_IRQ) {
		assert(!arg);
		tx_handler = handler;
		return 0;
	}
	assert(irq == VIC_USART1_RX_IRQ && !arg);
	irq_handler = handler;
	return 0;
}

void hal_irq_enable(int irq) {
	if (irq == VIC_USART1_TX_IRQ) {
		tx_enabled = true;
		return;
	}
	assert(irq == VIC_USART1_RX_IRQ);
	irq_enabled = true;
}

void hal_irq_disable(int irq) {
	if (irq == VIC_USART1_TX_IRQ) {
		tx_enabled = false;
		return;
	}
	assert(irq == VIC_USART1_RX_IRQ);
	irq_enabled = false;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t flags) {
	(void)flags;
}

static void receive(unsigned n) {
	assert(irq_enabled && !pending && n <= 8);
	pending = n;
	USART_FSTAT(USART1) = n;
	irq_handler(VIC_USART1_RX_IRQ, NULL);
}

static void stopped(void) {
	assert(!tx_enabled);
	assert(reset == 2 && !irq_enabled && !USART_IMSC(USART1) && !USART_CON(USART1));
	/* CLK32 stays on after close, as in stock. */
	for (unsigned i = 0; i < 128; i++)
		assert(gpio[i] == original[i] || (i == GPIO_DSPIN0 && gpio[i] == HAL_GPIO_OUT_ALT(1)));
	assert(platform_bt_read(NULL, 0) == -ENODEV);
	assert(platform_bt_write(NULL, 0) == -ENODEV);
}

/* The phones with a BRF6150 on USART1 (hal/src/usart/bt_uart.c). */
static bool has_brf(void) {
	enum fw89_phone p = fw89_board()->phone;
	return p == FW89_PHONE_EL71 || p == FW89_PHONE_E71 || p == FW89_PHONE_S75 || p == FW89_PHONE_S68;
}

int main(void) {
	uint8_t b[1024];
	for (size_t i = 0; i < 128; ++i)
		original[i] = gpio[i] = i;
	/* The W2182 alone (S75): its bypass releases CLK32 and the bit clears. */
	hal_clk32_request();
	assert(cgu_con2 & CGU_CON2_CLK32K_EN);
	hal_clk32_release();
	assert(!(cgu_con2 & CGU_CON2_CLK32K_EN));
	for (unsigned i = 0; i < FW89_IMAGE_BOARDS; i++) {
		fw89_board_set(&fw89_boards[i]);
		if (!has_brf())
			assert(platform_bt_open() == -ENODEV && !reset);
	}
	fw89_board_set(&fw89_boards[0]);
	assert(has_brf());
	assert(platform_bt_open() == -ERANGE && !reset);
	fpi = 52000000;
	fail_high = true;
	assert(platform_bt_open() == -EIO);
	stopped();
	fail_high = false;
	now = UINT32_MAX - 50000;
	assert(platform_bt_open() == -ETIMEDOUT);
	stopped();
	ready = true;
	assert(platform_bt_open() == 0);
	assert(cgu_con2 & CGU_CON2_CLK32K_EN);
	/* The W2182's power-up and bypass don't take the BRF6150's clock away. */
	hal_clk32_request();
	hal_clk32_release();
	assert(cgu_con2 & CGU_CON2_CLK32K_EN);
	assert(GPIO_PIN(GPIO_DSPIN0) == HAL_GPIO_OUT_ALT(1));
	assert(platform_bt_open() == -EBUSY);
	assert(platform_bt_set_baud(0) == -ERANGE);
	assert(platform_bt_set_baud(3250001) == -ERANGE);
	assert(platform_bt_set_baud(921600) == 0);
	assert(USART_BG(USART1) == 2 && USART_FDV(USART1) == 436);
	assert(platform_bt_set_baud(3250000) == 0);
	assert(USART_BG(USART1) == 0 && USART_FDV(USART1) == 0);
	assert(USART_CON(USART1) & USART_CON_CON_R);
	assert(GPIO_PIN(17) == 17 && (GPIO_PIN(110) & GPIO_OS_ALT2) == GPIO_OS_ALT2);
	assert(USART_FCCON(USART1) & USART_FCCON_RTSEN);
	assert(USART_FCCON(USART1) & USART_FCCON_CTSEN);
	assert((USART_FCCON(USART1) & USART_FCCON_RTS_TRIGGER) == (3u << USART_FCCON_RTS_TRIGGER_SHIFT));
	assert(platform_bt_read(b, sizeof(b)) == 0);
	assert(platform_bt_read(NULL, 1) == -EINVAL);
	assert(platform_bt_write(NULL, 1) == -EINVAL);
	assert(platform_bt_write((const uint8_t *)"ABC", 3) == 0 && USART_TXB(USART1) == 'C');
	assert(platform_bt_write_polled((const uint8_t *)"ABCDEFGHIJKLMNOPQ", 17) == 0);
	assert(!tx_irqs && USART_TXB(USART1) == 'Q');
	assert(platform_bt_write((const uint8_t *)"ABCDEFGHIJKLMNOPQ", 17) == 0);
	assert(tx_irqs == 2 && USART_TXB(USART1) == 'Q' && USART_IMSC(USART1) == USART_IMSC_RX);
	receive(6);
	assert(platform_bt_set_baud(921600) == -EBUSY);
	assert(platform_bt_read(b, 2) == 2 && b[0] == 1 && b[1] == 2);
	assert(platform_bt_read(b, sizeof(b)) == 4 && b[0] == 3 && b[3] == 6);
	for (int i = 0; i < 128; ++i)
		receive(8);
	receive(6);
	assert(!USART_IMSC(USART1) && pending == 6);
	assert(platform_bt_read(b, sizeof(b)) == 1024);
	for (unsigned i = 0; i < sizeof(b); ++i)
		assert(b[i] == (uint8_t)(i + 7));
	assert(USART_IMSC(USART1) && platform_bt_read(b, sizeof(b)) == 6);
	USART_CON(USART1) |= USART_CON_OE;
	assert(platform_bt_read(b, 1) == -EIO);
	platform_bt_close();
	stopped();
	hal_clk32_request();
	hal_clk32_release();
	assert(cgu_con2 & CGU_CON2_CLK32K_EN);
	assert(platform_bt_open() == 0);
	USART_CON(USART1) |= USART_CON_FE;
	assert(USART_CON(USART1) == 0x8ad1);
	assert(platform_bt_read(b, 1) == -EIO);
	platform_bt_close();
	assert(platform_bt_open() == 0 && platform_bt_read(b, 1) == 0);
	USART_FSTAT(USART1) = 8u << USART_FSTAT_TXFFL_SHIFT;
	assert(platform_bt_set_baud(921600) == -EBUSY);
	assert(platform_bt_write(b, 1) == -ETIMEDOUT);
	platform_bt_close();
	platform_bt_close();
	stopped();
	/* The other phones of the image have the same wiring (doc/hw/board-e71.md facts 6-8,
	 * board-s75.md fact 41, board-s68.md fact 57). */
	for (unsigned i = 1; i < FW89_IMAGE_BOARDS; i++) {
		fw89_board_set(&fw89_boards[i]);
		if (!has_brf())
			continue;
		USART_FSTAT(USART1) = 0;
		assert(platform_bt_open() == 0 && reset == 6);
		platform_bt_close();
	}
	stopped();
	puts("PASS");
	return 0;
}
