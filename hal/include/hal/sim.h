/* SPDX-License-Identifier: MIT */
/*
 * The SIM interface: an ISO 7816 smart card on the SGOLD2 SIM module (doc/hw/gsm-l1-calibration.md
 * facts 10-13), in character mode. The module frames one byte at a time: a write to TXB sends a
 * byte, and every byte sent or received raises the UARTOK status, which the functions below wait
 * for. The protocol (ATR, PPS, T=0) is platform/sim's; this is the line.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The card's clock, FPI1 / 4 / RMC with RMC = 4: the stock's 3.25 MHz. */
#define HAL_SIM_CLOCK_HZ 3250000u
/* Clocks per ETU after a reset: 372 (BRF 93). */
#define HAL_SIM_ETU_DEFAULT 372u

/* The module's clock and event mask (stock 1.2558 s): RMC 4, byte complete, parity error and
 * overrun as events, no interrupt unmasked. Call once at boot. */
void hal_sim_init(void);
/* The card's reset: the interface, 372 clocks per ETU, the I/O line, the clock and the UART on,
 * reset low for the standard's 40 000 clocks, then reset high (stock 2.0651 s). */
void hal_sim_reset(void);
/* Clocks per ETU from now on: BRF = clocks / 4 (the ATR's TA1 and a PPS give 32, so BRF 8, the
 * stock's value). The byte timings below follow. */
void hal_sim_etu(unsigned int clocks);
/* The ETU in microseconds at the current setting. */
unsigned int hal_sim_etu_us(void);
/* One byte either way, waiting up to timeout_us for the line to finish it. -ETIMEDOUT when the
 * line stays silent, -EIO on a parity error or an overrun. */
int hal_sim_send(uint8_t byte, uint32_t timeout_us);
int hal_sim_receive(uint8_t *byte, uint32_t timeout_us);
/* Card off: reset low, then the UART, the clock, the I/O line and the interface off. */
void hal_sim_off(void);
