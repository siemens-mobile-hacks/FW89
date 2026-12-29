/* SPDX-License-Identifier: MIT */
/*
 * Polled USART0. Register use and the baud-rate formula follow the bsp's lib/usart.c (MIT,
 * pmb887x-dev, Copyright (c) 2016-2026): baud = FPI1 / 16 x FDV / 512 / (BG + 1).
 */
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/boot.h>
#include <hal/usart.h>

#define FIFO_SIZE 8
#define BG_MAX    8192
#define FDV_SCALE 512

/* The stock leaves autobaud detection on (doc/hw/usart.md fact 7): off, or the line doesn't run at
 * the dividers' rate. */
void hal_usart0_autobaud_off(void) {
	USART_WHBABCON(USART0) = USART_WHBABCON_CLRABEN;
	USART_ABCON(USART0) = 0;
	USART_WHBABSTAT(USART0) = USART_WHBABSTAT_CLRFCSDET | USART_WHBABSTAT_CLRFCCDET |
	                          USART_WHBABSTAT_CLRSCSDET | USART_WHBABSTAT_CLRSCCDET |
	                          USART_WHBABSTAT_CLRDETWAIT;
}

/* BG and FDV for baud: the whole part of the divider in BG, the rest in FDV's 1/512 steps.
 * Returns the rate they give. */
static uint32_t dividers(uint32_t baud, uint32_t *bg, uint32_t *fdv) {
	uint32_t max_baud = hal_clock_fpi1_hz() / 16;
	uint32_t divider = baud ? max_baud / baud : BG_MAX;
	uint32_t f;

	if (divider > BG_MAX)
		divider = BG_MAX;
	if (divider == 0)
		divider = 1;
	f = (uint32_t)(((uint64_t)baud * divider * FDV_SCALE + max_baud / 2) / max_baud);
	if (f >= FDV_SCALE || f == 0)
		f = FDV_SCALE;
	*bg = divider - 1;
	*fdv = f == FDV_SCALE ? 0 : f;
	return (uint32_t)((uint64_t)max_baud * f / FDV_SCALE / divider);
}

uint32_t hal_usart0_rate(uint32_t baud) {
	uint32_t bg, fdv;

	return dividers(baud, &bg, &fdv);
}

void hal_usart0_set_baud(uint32_t baud) {
	uint32_t bg, fdv;

	dividers(baud, &bg, &fdv);
	USART_BG(USART0) = bg;
	USART_FDV(USART0) = fdv;
}

static void take_pins(void) {
	GPIO_PIN(FW89_GPIO_AC_RX) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(FW89_GPIO_AC_TX) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
#ifdef FW89_BOARD_CPU_PMB8875
	/* Close the external serial switch too, including after a cold flash boot. */
	GPIO_PIN(FW89_GPIO_SERIAL_EN) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH;
#endif
}

void hal_usart0_connect(bool on) {
	if (on) {
		take_pins();
		USART_WHBCON(USART0) = USART_WHBCON_CLRFE | USART_WHBCON_CLROE;
	}
	USART_WHBCON(USART0) = on ? USART_WHBCON_SETREN : USART_WHBCON_CLRREN;
}

void hal_usart0_init(uint32_t baud) {
	uint32_t bg, fdv;

	dividers(baud, &bg, &fdv);
	USART_CLC(USART0) = 1 << MOD_CLC_RMC_SHIFT;
	hal_usart0_autobaud_off();
	USART_BG(USART0) = bg;
	USART_FDV(USART0) = fdv;
	USART_CON(USART0) = USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_REN | USART_CON_FDE |
	                    USART_CON_CON_R;
	USART_WHBCON(USART0) = USART_WHBCON_SETREN;
	USART_RXFCON(USART0) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU;
	USART_TXFCON(USART0) = USART_TXFCON_TXFEN | USART_TXFCON_TXFFLU;

	take_pins();
}

uint32_t hal_usart0_baud(void) {
	uint32_t fdv = USART_FDV(USART0);
	uint32_t divider = (USART_BG(USART0) & (BG_MAX - 1)) + 1;

	if ((USART_CON(USART0) & USART_CON_FDE) == 0 || fdv == 0)
		fdv = FDV_SCALE;
	return (uint32_t)((uint64_t)(hal_clock_fpi1_hz() / 16) * fdv / FDV_SCALE / divider);
}

uint32_t hal_usart0_console_baud(void) {
	return (USART_ABCON(USART0) & USART_ABCON_ABEN) ? 0 : hal_usart0_baud();
}

static uint32_t tx_level(void) {
	return (USART_FSTAT(USART0) & USART_FSTAT_TXFFL) >> USART_FSTAT_TXFFL_SHIFT;
}

void hal_usart0_putc(char c) {
	while (tx_level() >= FIFO_SIZE)
		;
	USART_TXB(USART0) = (uint8_t)c;
}

void hal_usart0_puts(const char *s) {
	while (*s)
		hal_usart0_putc(*s++);
}

void hal_usart0_flush(void) {
	while (tx_level() != 0)
		;
	while ((USART_RIS(USART0) & USART_RIS_TX) == 0)
		;
	USART_ICR(USART0) = USART_ICR_TX;
}
