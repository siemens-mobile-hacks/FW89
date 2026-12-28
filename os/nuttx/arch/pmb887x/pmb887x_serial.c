/* SPDX-License-Identifier: MIT */
/*
 * USART0, the serial console on the accessory connector: interrupt-driven NuttX lower half
 * (doc/hw/usart.md). hal/src/usart sets the line up (8N1, FIFOs); this file adds the
 * interrupts. Receive: RX is raised when the receive FIFO holds RXFITL characters. Transmit: TB
 * is raised when the transmit FIFO drains to TXFITL characters; it is an event, so enabling it
 * fills the FIFO directly.
 *
 * With PMB887X_CONSOLE_GATE the UART is /dev/ttyS0 and /dev/console a gate in front of it: the
 * same port, but platform_console_mute() drops what is written through the gate (stdio) while a
 * PC's OBEX link owns the port (services/obexd, doc/obex.md). The link writes to /dev/ttyS0, and
 * so does syslog, which checks platform_console_muted() itself (fw89_syslog.c).
 *
 * TCGETS and TCSETS carry the speed (c_speed): a change waits for the transmitter to drain, then
 * rewrites only the dividers, as the stock switches speed (doc/hw/usart-speed.md).
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <termios.h>

#include <nuttx/arch.h>
#include <nuttx/fs/fs.h>
#include <nuttx/init.h>
#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/serial/serial.h>
#include <nuttx/signal.h>

#include <platform/console.h>
#if defined(CONFIG_FS_SIEFFS) && \
    (!defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL))
#define FW89_LOGS
#include <platform/logs.h>
#endif

#include <hal/stm.h>
#include <hal/usart.h>
#include <hal/wdt.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>

#include "arm_internal.h"
#include "chip.h"

#ifdef USE_SERIALDRIVER

#define FIFO_SIZE 8
#define RX_LEVEL  1
#define TX_LEVEL  2

static int usart_setup(struct uart_dev_s *dev);
static void usart_shutdown(struct uart_dev_s *dev);
static int usart_attach(struct uart_dev_s *dev);
static void usart_detach(struct uart_dev_s *dev);
static int usart_ioctl(struct file *filep, int cmd, unsigned long arg);
static int usart_receive(struct uart_dev_s *dev, unsigned int *status);
static void usart_rxint(struct uart_dev_s *dev, bool enable);
static bool usart_rxavailable(struct uart_dev_s *dev);
static void usart_send(struct uart_dev_s *dev, int ch);
static void usart_txint(struct uart_dev_s *dev, bool enable);
static bool usart_txready(struct uart_dev_s *dev);
static bool usart_txempty(struct uart_dev_s *dev);

static const struct uart_ops_s g_usart_ops = {
        .setup = usart_setup,
        .shutdown = usart_shutdown,
        .attach = usart_attach,
        .detach = usart_detach,
        .ioctl = usart_ioctl,
        .receive = usart_receive,
        .rxint = usart_rxint,
        .rxavailable = usart_rxavailable,
        .send = usart_send,
        .txint = usart_txint,
        .txready = usart_txready,
        .txempty = usart_txempty,
};

static char g_usart0_rxbuf[CONFIG_UART0_RXBUFSIZE];
static char g_usart0_txbuf[CONFIG_UART0_TXBUFSIZE];

static uart_dev_t g_usart0 = {
#ifdef CONFIG_UART0_SERIAL_CONSOLE
        .isconsole = true,
#endif
        .recv = {.size = CONFIG_UART0_RXBUFSIZE, .buffer = g_usart0_rxbuf},
        .xmit = {.size = CONFIG_UART0_TXBUFSIZE, .buffer = g_usart0_txbuf},
        .ops = &g_usart_ops,
};

static uint32_t rx_level(void) {
	return (USART_FSTAT(USART0) & USART_FSTAT_RXFFL) >> USART_FSTAT_RXFFL_SHIFT;
}

static uint32_t tx_level(void) {
	return (USART_FSTAT(USART0) & USART_FSTAT_TXFFL) >> USART_FSTAT_TXFFL_SHIFT;
}

static void imsc_modify(uint32_t clear, uint32_t set) {
	irqstate_t flags = up_irq_save();

	USART_IMSC(USART0) = (USART_IMSC(USART0) & ~clear) | set;
	up_irq_restore(flags);
}

/* What the port was asked to run at: the console's start speed, then TCSETS's. */
static uint32_t g_baud;

static struct platform_console_stats g_stats;
static uint32_t g_last_rx_us, g_last_tx_us;

/* One 8N1 character at the current speed, rounded up. */
static uint32_t char_us(void) {
	return 10000000u / (g_baud ? g_baud : CONFIG_UART0_BAUD) + 1;
}

static void usart_hw_init(void) {
	g_baud = pmb887x_console_baud();
	hal_usart0_init(g_baud);
	USART_IMSC(USART0) = 0;
	USART_RXFCON(USART0) = USART_RXFCON_RXFEN | RX_LEVEL << USART_RXFCON_RXFITL_SHIFT;
	USART_TXFCON(USART0) = USART_TXFCON_TXFEN | TX_LEVEL << USART_TXFCON_TXFITL_SHIFT;
	USART_CON(USART0) |= USART_CON_FEN | USART_CON_OEN;
	USART_WHBCON(USART0) = USART_WHBCON_CLRFE | USART_WHBCON_CLROE;
	USART_ICR(USART0) = 0xFF;
}

static int usart_setup(struct uart_dev_s *dev) {
	UNUSED(dev);

	/* Let polled console output leave first; reprogramming flushes the FIFOs. */
	while (tx_level() != 0)
		;
	up_udelay(100);
	usart_hw_init();
	return OK;
}

static void usart_shutdown(struct uart_dev_s *dev) {
	UNUSED(dev);
	USART_IMSC(USART0) = 0;
}

static int usart_interrupt(int irq, void *context, void *arg) {
	struct uart_dev_s *dev = arg;
	uint32_t mis = USART_MIS(USART0);

	UNUSED(irq);
	UNUSED(context);

	if (mis & USART_MIS_RX) {
		uint32_t con = USART_CON(USART0);

		if (con & (USART_CON_FE | USART_CON_OE)) {
			USART_WHBCON(USART0) = USART_WHBCON_CLRFE | USART_WHBCON_CLROE;
			g_stats.framing += (con & USART_CON_FE) != 0;
			g_stats.overrun += (con & USART_CON_OE) != 0;
		}
		USART_ICR(USART0) = USART_ICR_RX;
		uart_recvchars(dev);
	}
	if (mis & USART_MIS_TB) {
		USART_ICR(USART0) = USART_ICR_TB;
		uart_xmitchars(dev);
	}
	return OK;
}

static int usart_attach(struct uart_dev_s *dev) {
	int ret = irq_attach(VIC_USART0_RX_IRQ, usart_interrupt, dev);

	if (ret == OK)
		ret = irq_attach(VIC_USART0_TBUF_IRQ, usart_interrupt, dev);
	if (ret != OK)
		return ret;
	up_enable_irq(VIC_USART0_RX_IRQ);
	up_enable_irq(VIC_USART0_TBUF_IRQ);
	return OK;
}

static void usart_detach(struct uart_dev_s *dev) {
	UNUSED(dev);
	up_disable_irq(VIC_USART0_RX_IRQ);
	up_disable_irq(VIC_USART0_TBUF_IRQ);
	irq_detach(VIC_USART0_RX_IRQ);
	irq_detach(VIC_USART0_TBUF_IRQ);
}

/* A speed the dividers can't make within 2 % is refused. */
static int set_speed(uint32_t baud) {
	uint32_t rate = hal_usart0_rate(baud);

	if (baud == 0 || rate < baud - baud / 50 || rate > baud + baud / 50)
		return -EINVAL;
	while (tx_level() != 0)
		;
	up_udelay(2 * char_us());
	hal_usart0_set_baud(baud);
	g_baud = baud;
	return OK;
}

static int usart_ioctl(struct file *filep, int cmd, unsigned long arg) {
	struct termios *t = (struct termios *)(uintptr_t)arg;

	UNUSED(filep);
	switch (cmd) {
		case TCGETS:
			if (t == NULL)
				return -EINVAL;
			t->c_cflag = CS8 | CREAD | CLOCAL;
			t->c_speed = g_baud;
			return OK;
		case TCSETS:
			if (t == NULL)
				return -EINVAL;
			return t->c_speed == g_baud ? OK : set_speed(t->c_speed);
		default:
			return -ENOTTY;
	}
}

static int usart_receive(struct uart_dev_s *dev, unsigned int *status) {
	UNUSED(dev);
	*status = 0;
	g_stats.rx++;
	g_last_rx_us = hal_stm_us();
	return (int)(USART_RXB(USART0) & 0xFF);
}

static void usart_rxint(struct uart_dev_s *dev, bool enable) {
	UNUSED(dev);
	if (enable)
		imsc_modify(0, USART_IMSC_RX);
	else
		imsc_modify(USART_IMSC_RX, 0);
}

static bool usart_rxavailable(struct uart_dev_s *dev) {
	UNUSED(dev);
	return rx_level() != 0;
}

static void usart_send(struct uart_dev_s *dev, int ch) {
	UNUSED(dev);
	USART_TXB(USART0) = (uint8_t)ch;
	g_stats.tx++;
	g_last_tx_us = hal_stm_us();
}

static void usart_txint(struct uart_dev_s *dev, bool enable) {
	if (!enable) {
		imsc_modify(USART_IMSC_TB, 0);
		return;
	}

	irqstate_t flags = enter_critical_section();
	imsc_modify(0, USART_IMSC_TB);
	uart_xmitchars(dev);
	leave_critical_section(flags);
}

static bool usart_txready(struct uart_dev_s *dev) {
	UNUSED(dev);
	return tx_level() < FIFO_SIZE;
}

static bool usart_txempty(struct uart_dev_s *dev) {
	UNUSED(dev);
	return tx_level() == 0;
}

void arm_earlyserialinit(void) {
	usart_hw_init();
}

#ifdef CONFIG_PMB887X_CONSOLE_GATE
static volatile bool g_console_muted, g_usb_probe;
static volatile unsigned int g_writers;

static int gate_open(FAR struct file *filep) {
	FAR struct file *uart = kmm_zalloc(sizeof(*uart));
	int ret;

	if (!uart)
		return -ENOMEM;
	ret = file_open(uart, "/dev/ttyS0", filep->f_oflags);
	if (ret < 0) {
		kmm_free(uart);
		return ret;
	}
	filep->f_priv = uart;
	return OK;
}

static int gate_close(FAR struct file *filep) {
	FAR struct file *uart = filep->f_priv;
	int ret = file_close(uart);

	kmm_free(uart);
	return ret;
}

static ssize_t gate_read(FAR struct file *filep, FAR char *buf, size_t len) {
	return file_read(filep->f_priv, buf, len);
}

static ssize_t gate_write(FAR struct file *filep, FAR const char *buf, size_t len) {
#ifdef FW89_LOGS
	platform_log_feed_stdio(buf, len);
#endif
	if (!platform_console_begin())
		return (ssize_t)len;

	ssize_t ret = file_write(filep->f_priv, buf, len);
	platform_console_end();
	return ret;
}

static int gate_ioctl(FAR struct file *filep, int cmd, unsigned long arg) {
	return file_ioctl(filep->f_priv, cmd, arg);
}

static int gate_poll(FAR struct file *filep, FAR struct pollfd *fds, bool setup) {
	return file_poll(filep->f_priv, fds, setup);
}

static const struct file_operations g_gate_ops = {
        .open = gate_open,
        .close = gate_close,
        .read = gate_read,
        .write = gate_write,
        .ioctl = gate_ioctl,
        .poll = gate_poll,
};
#endif

void arm_serialinit(void) {
#ifdef CONFIG_PMB887X_CONSOLE_GATE
	uart_register("/dev/ttyS0", &g_usart0);
	register_driver("/dev/console", &g_gate_ops, 0666, NULL);
#else
#ifdef CONFIG_UART0_SERIAL_CONSOLE
	uart_register("/dev/console", &g_usart0);
#endif
	uart_register("/dev/ttyS0", &g_usart0);
#endif
}

#endif /* USE_SERIALDRIVER */

int platform_console_muted(void) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	return g_console_muted || g_usb_probe;
#else
	return 0;
#endif
}

int platform_console_begin(void) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	irqstate_t flags = up_irq_save();
	bool open = !platform_console_muted();

	if (open)
		g_writers++;
	up_irq_restore(flags);
	return open;
#else
	return 1;
#endif
}

void platform_console_end(void) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	irqstate_t flags = up_irq_save();

	g_writers--;
	up_irq_restore(flags);
#endif
}

int platform_console_flush(void) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	for (unsigned int ms = 0; ms < 200; ms++) {
		bool last = g_writers == 0;
		irqstate_t flags = enter_critical_section();

		g_usart0.xmit.tail = g_usart0.xmit.head;
		uart_datasent(&g_usart0);
		leave_critical_section(flags);
		if (last)
			return 0;
		nxsig_usleep(1000);
	}
	return -ETIMEDOUT;
#else
	return 0;
#endif
}

#define RX_FOLLOWS_US 2000000u

int platform_console_busy(void) {
#ifdef USE_SERIALDRIVER
	uint32_t now = hal_stm_us();

	return g_usart0.xmit.head != g_usart0.xmit.tail || tx_level() != 0 ||
	       now - g_last_tx_us < 2 * char_us() || now - g_last_rx_us < RX_FOLLOWS_US;
#else
	return 0;
#endif
}

void platform_console_stats(struct platform_console_stats *out) {
#ifdef USE_SERIALDRIVER
	irqstate_t flags = up_irq_save();

	*out = g_stats;
	up_irq_restore(flags);
#else
	*out = (struct platform_console_stats){0};
#endif
}

void platform_console_usb_probe(int on) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	g_usb_probe = on != 0;
#else
	UNUSED(on);
#endif
}

int platform_console_mute(int on) {
#if defined(USE_SERIALDRIVER) && defined(CONFIG_PMB887X_CONSOLE_GATE)
	g_console_muted = on != 0;
	return 0;
#else
	UNUSED(on);
	return -ENOSYS;
#endif
}

/* The FIFO's level reaches 0 with the last character still in the shift register: two character
   times. */
#ifdef USE_SERIALDRIVER
#define DRAIN_TAIL_US (2 * char_us())
#else
#define DRAIN_TAIL_US 200u
#endif

uint32_t platform_console_rate(uint32_t baud) {
	return hal_usart0_rate(baud);
}

/* Without a character leaving for so long, none will: at the console's rate one takes 87 us. */
#define DRAIN_STUCK_MS 200u

int platform_console_drain(unsigned int timeout_ms) {
	unsigned int stuck = 0;
#ifdef USE_SERIALDRIVER
	/* Other threads go on writing: up to the last character that is queued now. */
	irqstate_t flags = up_irq_save();
	const int queued = g_usart0.xmit.head - g_usart0.xmit.tail;
	const uint32_t last = g_stats.tx + (uint32_t)(queued < 0 ? queued + g_usart0.xmit.size : queued);
	up_irq_restore(flags);
	uint32_t left = 0;
#else
	uint32_t left = tx_level();
#endif

	for (unsigned int ms = 0;; ms++) {
#ifdef USE_SERIALDRIVER
		/* In this order: a character sent in between makes it too few, not too many. */
		const uint32_t sent = g_stats.tx, now = sent - tx_level();
		const bool empty = (int32_t)(now - last) >= 0 ||
		                   (g_usart0.xmit.head == g_usart0.xmit.tail && tx_level() == 0);
#else
		const uint32_t now = tx_level();
		const bool empty = now == 0;
#endif
		if (empty) {
			up_udelay(DRAIN_TAIL_US);
			return 0;
		}
		stuck = ms && now == left ? stuck + 1 : 0;
		left = now;
		if (ms >= timeout_ms || stuck >= DRAIN_STUCK_MS)
			return -ETIMEDOUT;
		up_mdelay(1);
	}
}

/* Polled, for syslog and crash dumps; SYSLOG_CRLF already turns "\n" into "\r\n". */
/* Syslog's path from interrupt context and before the console exists: CR LF as the console
 * driver writes it (configs/common/base.defconfig, SYSLOG_CRLF off). */
void up_putc(int ch) {
	/* A panic's dump takes seconds on the UART. */
	if (OSINIT_IS_PANIC())
		hal_pmic_wdt_poll();
#ifdef FW89_LOGS
	char c = (char)ch;
	platform_log_feed(&c, 1);
#endif
	if (ch == '\n')
		hal_usart0_putc('\r');
	hal_usart0_putc((char)ch);
}
