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

/* 1 while muted. */
int platform_console_muted(void);

/* Waits until everything written to the console has left the UART, at most timeout_ms. Call it
   with interrupts enabled, from a thread. Returns 0, or -ETIMEDOUT. */
int platform_console_drain(unsigned int timeout_ms);

/* The rate the UART would run at when asked for baud (termios c_speed on /dev/ttyS0, which
   refuses a speed more than 2 % off). */
uint32_t platform_console_rate(uint32_t baud);

#endif
