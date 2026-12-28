/* SPDX-License-Identifier: MIT */
/*
 * The serial console, which a PC's OBEX link shares (services/obexd, doc/obex.md). The link
 * reads and writes the port as /dev/ttyS0; everything else writes through /dev/console.
 */
#ifndef FW89_PLATFORM_CONSOLE_H
#define FW89_PLATFORM_CONSOLE_H

#include <stdint.h>

/* While on, what is written to /dev/console (stdio, syslog) is dropped; /dev/ttyS0 still writes.
   0, or -ENOSYS on an image without the gate (CONFIG_PMB887X_CONSOLE_GATE). */
int platform_console_mute(int on);

/* A separate gate for the USB worker. Releasing it leaves OBEX's mute intact. */
void platform_console_usb_probe(int on);

/* 1 while either gate is closed. */
int platform_console_muted(void);

/* Around a write to /dev/ttyS0 that honours the mute: 0 while muted (then no end). */
int platform_console_begin(void);
void platform_console_end(void);

/* After the mute: drops what the console hasn't sent yet and waits for the writes in progress, so
   that nothing of it follows. A line can end in the middle. Returns 0, or -ETIMEDOUT. From a
   thread. */
int platform_console_flush(void);

/* Whether the UART needs its clock: something is still being sent, or a character came in the last
   two seconds, so a PC's next one may follow. */
int platform_console_busy(void);

struct platform_console_stats {
	uint32_t rx, tx;           /* characters */
	uint32_t overrun, framing; /* error flags seen: each stands for one or more characters */
};
void platform_console_stats(struct platform_console_stats *out);

/* Waits until what the console holds at the call has left the UART, at most timeout_ms and only while
   characters leave. A full queue, 2048, takes 178 ms at 115200 baud. Call it with interrupts enabled,
   from a thread. Returns 0, or -ETIMEDOUT. */
int platform_console_drain(unsigned int timeout_ms);

/* The rate the UART would run at when asked for baud (termios c_speed on /dev/ttyS0, which
   refuses a speed more than 2 % off). */
uint32_t platform_console_rate(uint32_t baud);

#endif
