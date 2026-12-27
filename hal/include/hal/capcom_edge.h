/* SPDX-License-Identifier: MIT */
/*
 * A CAPCOM channel as a pin's edge interrupt, as the SGOLD stocks use it for the connector's lines
 * (doc/hw/sgold-accessory.md fact 6). The pin's input function must be the channel's.
 */
#pragma once

#include <hal/gpio.h>
#include <hal/os.h>

struct hal_capcom_line {
	uint8_t unit, channel; /* CAPCOM0 or 1; 0..7 */
};

/* Switches the unit's clock on (it stays on), attaches the handler and leaves the line off. Returns 0
 * or a negative value. */
int hal_capcom_edge_attach(struct hal_capcom_line line, hal_irq_handler_t handler, void *arg);
/* Forgets a request that waits, then asks for the edge's interrupts; HAL_EXTI_OFF: for none. The
 * handler runs until it calls this again: the request isn't cleared for it. */
void hal_capcom_edge(struct hal_capcom_line line, enum hal_exti_edge edge);
