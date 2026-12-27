/* SPDX-License-Identifier: MIT */
/* Polled USART0, the serial console on the accessory connector (AC_RX, AC_TX). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 8N1 at the given rate. Call again after FPI1 changes: the divider is derived from it. */
void hal_usart0_init(uint32_t baud);
/* The rate hal_usart0_init(baud) or hal_usart0_set_baud(baud) would give at today's FPI1. */
uint32_t hal_usart0_rate(uint32_t baud);
/* Only the dividers to baud, the line otherwise untouched, as the stock switches speed
 * (doc/hw/usart-speed.md). Wait until the last character has left first. */
void hal_usart0_set_baud(uint32_t baud);
/* The rate USART0 runs at now, from its dividers and FPI1. */
uint32_t hal_usart0_baud(void);
/*
 * The rate a host set up for the console (a RAM boot's loader): hal_usart0_baud(), or 0 while
 * autobaud detection is on, as the stock leaves it at the memory card boot's hand-over: the line
 * then runs at whatever the detector last found, not at the dividers' rate (doc/hw/usart.md fact 7).
 */
uint32_t hal_usart0_console_baud(void);
/* Autobaud detection off, the dividers kept: the line then runs at hal_usart0_baud(). */
void hal_usart0_autobaud_off(void);
/* off: the receiver stops and the caller takes both pins (another use of the connector's lines); what is
 * sent goes nowhere. on: the pins are the UART's again. Safe in interrupt handlers. */
void hal_usart0_connect(bool on);
void hal_usart0_putc(char c);
void hal_usart0_puts(const char *s);
/* Waits until the last character has left the shift register. */
void hal_usart0_flush(void);
