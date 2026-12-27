// SPDX-License-Identifier: MIT
// Standalone RAM receiver. No command accepts an address or executes data.
#include <pmb887x.h>
#include <cpu.h>
#include <stopwatch.h>
#include <usart.h>
#include <wdt.h>

#define LIMIT  131072u
#define MAGIC  0x39545255u
#define ERRORS (USART_CON_FE | USART_CON_OE)
#define CLEAR  (USART_WHBCON_CLRFE | USART_WHBCON_CLROE)

static uint8_t rx[LIMIT + 1];
static uint32_t received;
static uint32_t crc_table[256];

static void send(const void *data, unsigned size) {
	const uint8_t *p = data;
	while (size) {
		unsigned n = size > 256 ? 256 : size;
		usart_write(USART0, p, n);
		p += n;
		size -= n;
		wdt_serve();
	}
}

static uint32_t crc32(const uint8_t *data, unsigned size) {
	uint32_t crc = ~0u;
	for (unsigned i = 0; i < size; i++) {
		crc = (crc >> 8) ^ crc_table[(crc ^ data[i]) & 255];
		if (!(i & 4095))
			wdt_serve();
	}
	return ~crc;
}

// Count sticky flag observations, which can coalesce several UART errors.
// No serial output, pattern generation or CRC32 calculation in the hot loop.
static __SRAM void measure(unsigned length, unsigned seq, bool single) {
	uint32_t framed = 0, overrun = 0, first = ~0u, peak = 0, sum = 0, n = 0;
	uint32_t ready[] = {MAGIC, seq};
	USART_RXFCON(USART0) = USART_RXFCON_RXFFLU | (single ? 0 : USART_RXFCON_RXFEN);
	USART_ICR(USART0) = USART_ICR_RX;
	USART_WHBCON(USART0) = CLEAR;
	send(ready, sizeof(ready));
	stopwatch_t start = stopwatch_get();
	uint32_t last = STM_TIM0, served = last;
	const uint32_t timeout = cpu_get_stm_freq();
	while (n <= length) {
		uint32_t now = STM_TIM0;
		if (now - served >= timeout / 10) {
			wdt_serve();
			served = now;
		}
		unsigned level =
		        single ? !!(USART_RIS(USART0) & USART_RIS_RX) : usart_get_rx_fifo_level(USART0);
		uint32_t errors = USART_CON(USART0) & ERRORS;
		if (errors) {
			if (first == ~0u)
				first = n;
			framed += !!(errors & USART_CON_FE);
			overrun += !!(errors & USART_CON_OE);
			USART_WHBCON(USART0) = CLEAR;
		}
		if (!level) {
			if (now - last >= timeout)
				break;
			continue;
		}
		if (level > peak)
			peak = level;
		if (single)
			USART_ICR(USART0) = USART_ICR_RX;
		while (level-- && n <= length) {
			uint8_t byte = USART_RXB(USART0);
			if (n < length)
				sum ^= byte;
			rx[n++] = byte;
		}
		last = now;
	}
	uint32_t us = stopwatch_elapsed_us(start);
	USART_RXFCON(USART0) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU;
	received = n;
	uint32_t result[] = {MAGIC, seq, n, sum, n > length ? rx[length] : ~0u, framed, overrun, first,
	        peak, us, crc32(rx, n), 0};
	result[11] = crc32((const uint8_t *)result, sizeof(result) - 4);
	send(result, sizeof(result));
}

int main(void) {
	wdt_init();
	stopwatch_init();
	for (unsigned i = 0; i < 256; i++) {
		uint32_t c = i;
		for (unsigned j = 0; j < 8; j++)
			c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
		crc_table[i] = c;
	}
	USART_CON(USART0) |= USART_CON_FEN | USART_CON_OEN;
	USART_RXFCON(USART0) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU;
	uint32_t hello[] = {MAGIC, SCU_CHIPID, USART_CON(USART0), USART_BG(USART0), USART_FDV(USART0),
	        cpu_get_fpi1_freq(), USART_RXFCON(USART0)};
	send(hello, sizeof(hello));
	uint32_t cmd[5];
	unsigned n = 0;
	for (;;) {
		wdt_serve();
		if (!usart_get_rx_fifo_level(USART0))
			continue;
		((uint8_t *)cmd)[n++] = USART_RXB(USART0);
		if (n != sizeof(cmd))
			continue;
		if (cmd[0] != MAGIC || cmd[4] != crc32((const uint8_t *)cmd, 16)) {
			for (n = 0; n < sizeof(cmd) - 1; n++)
				((uint8_t *)cmd)[n] = ((uint8_t *)cmd)[n + 1];
			continue;
		}
		n = 0;
		if (cmd[1] == 3 && cmd[2] == received)
			send(rx, received);
		else if ((cmd[1] == 1 || cmd[1] == 2) && cmd[2] && cmd[2] <= LIMIT)
			measure(cmd[2], cmd[3], cmd[1] == 2);
	}
}
