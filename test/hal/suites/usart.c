/* SPDX-License-Identifier: MIT */
/*
 * The polled USART0 (hal/usart.h): the line hal_usart0_init sets up, the baud rate its divider
 * gives, hal_usart0_flush, the receiver through the internal loopback, and the TB interrupt
 * (doc/hw/usart.md). Results measured while the line runs at other rates are reported once the
 * console is back at 115200.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/boot.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>

#include "../tap.h"

#define CONSOLE_BAUD 115200u
#define FDV_SCALE    512u
#define FIFO_SIZE    8u
#define WAIT_US      20000u
/* Two 10-bit frames at 115200 baud. */
#define DRAIN_US 200u

#define LINE_CON \
	(USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_REN | USART_CON_FDE | USART_CON_CON_R)
#define CON_MODE_BITS                                                                             \
	(USART_CON_M | USART_CON_STP | USART_CON_REN | USART_CON_PEN | USART_CON_FDE | USART_CON_LB | \
	        USART_CON_CON_R)

/* baud = FPI1 / 16 x FDV / 512 / (BG + 1), FDV 0 meaning 512 (the bsp's lib/usart.c). */
static uint32_t line_baud(void) {
	uint32_t fdv = USART_FDV(USART0) ? USART_FDV(USART0) : FDV_SCALE;

	return (uint32_t)((uint64_t)hal_clock_fpi1_hz() / 16 * fdv / FDV_SCALE /
	                  (USART_BG(USART0) + 1));
}

/*
 * hal_usart0_flush returns once RIS.TX is set, which the emulator raises while the last character
 * is still being shifted out (doc/hw/usart.md fact 5); wait for that character as the NuttX
 * driver does before the line is reprogrammed or looped back.
 */
static void drain(void) {
	hal_usart0_flush();
	hal_udelay(DRAIN_US);
}

static void test_line(void) {
	tap_eq_u32("8N1, receiver on, fractional divider, running", LINE_CON,
	        USART_CON(USART0) & CON_MODE_BITS);
	tap_ok((USART_CLC(USART0) & (MOD_CLC_DISR | MOD_CLC_DISS)) == 0, "module clock on");
	uint32_t baud = line_baud();
	tap_in_range("the console runs at 115200 baud (within 1 %)", baud,
	        CONSOLE_BAUD - CONSOLE_BAUD / 100, CONSOLE_BAUD + CONSOLE_BAUD / 100);
	tap_ok((GPIO_PIN(FW89_GPIO_AC_TX) & GPIO_PS) == GPIO_PS_ALT &&
	                (GPIO_PIN(FW89_GPIO_AC_RX) & GPIO_PS) == GPIO_PS_ALT,
	        "AC_TX and AC_RX are switched to the USART");
}

static void test_rates(void) {
	static const uint32_t rates[] = {9600, 57600, 230400, 460800};
	uint32_t got[sizeof(rates) / sizeof(rates[0])];

	tap_diag("switching rates; the console is silent meanwhile");
	drain();
	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		hal_usart0_init(rates[i]);
		got[i] = line_baud();
	}
	hal_usart0_init(CONSOLE_BAUD);
	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		uint32_t want = rates[i];
		tap_ok(got[i] >= want - want / 100 && got[i] <= want + want / 100,
		        "hal_usart0_init(%u) gives %u baud (within 1 %%)", (unsigned)want,
		        (unsigned)got[i]);
	}
}

static void test_flush(void) {
	hal_usart0_puts("# flush\n");
	hal_usart0_flush();
	tap_eq_u32("hal_usart0_flush empties the transmit FIFO", 0,
	        (USART_FSTAT(USART0) & USART_FSTAT_TXFFL) >> USART_FSTAT_TXFFL_SHIFT);
}

static void test_loopback(void) {
	/* A TAP comment line: the bytes may also leave on TXD (the emulator sends them). */
	static const char sent[FIFO_SIZE + 1] = "# loop!\n";
	char received[FIFO_SIZE];
	unsigned int n = 0;

	hal_usart0_puts("# looping the line back\n");
	drain();
	uint32_t con = USART_CON(USART0);
	USART_RXFCON(USART0) |= USART_RXFCON_RXFFLU;
	USART_CON(USART0) = (con & ~USART_CON_CON_R) | USART_CON_LB;
	USART_CON(USART0) = con | USART_CON_LB;
	for (unsigned i = 0; i < FIFO_SIZE; i++)
		hal_usart0_putc(sent[i]);
	uint32_t start = hal_stm_us();
	while (n < FIFO_SIZE && hal_stm_us() - start < WAIT_US) {
		if (USART_FSTAT(USART0) & USART_FSTAT_RXFFL)
			received[n++] = (char)USART_RXB(USART0);
	}
	drain();
	USART_CON(USART0) = con & ~USART_CON_CON_R;
	USART_CON(USART0) = con;

	bool same = n == FIFO_SIZE;
	for (unsigned i = 0; same && i < FIFO_SIZE; i++)
		same = received[i] == sent[i];
	tap_ok(same, "8 bytes sent with hal_usart0_putc come back through the receiver");
	for (unsigned i = 0; !same && i < n; i++)
		tap_diag("received[%u] = %02x, sent %02x", i, (unsigned)(uint8_t)received[i],
		        (unsigned)(uint8_t)sent[i]);
}

static volatile uint32_t tb_events;

static void tb_handler(int irq, void *arg) {
	(void)irq;
	(void)arg;
	USART_ICR(USART0) = USART_ICR_TB;
	USART_IMSC(USART0) &= ~USART_IMSC_TB;
	tb_events++;
}

static void test_tb_interrupt(void) {
	hal_usart0_flush();
	USART_ICR(USART0) = USART_ICR_TB;
	hal_irq_attach(VIC_USART0_TBUF_IRQ, tb_handler, 0);
	hal_irq_enable(VIC_USART0_TBUF_IRQ);
	USART_IMSC(USART0) |= USART_IMSC_TB;
	hal_usart0_puts("# TB\n");
	uint32_t start = hal_stm_us();
	while (tb_events == 0 && hal_stm_us() - start < WAIT_US)
		;
	hal_irq_disable(VIC_USART0_TBUF_IRQ);
	USART_IMSC(USART0) &= ~USART_IMSC_TB;
	hal_irq_attach(VIC_USART0_TBUF_IRQ, 0, 0);
	tap_ok(tb_events > 0, "transmitting raises TB through the VIC (USART0 TBUF, line %d)",
	        VIC_USART0_TBUF_IRQ);
}

HALTEST_SUITE(usart) {
	test_line();
	test_rates();
	test_flush();
	test_loopback();
	test_tb_interrupt();
}
