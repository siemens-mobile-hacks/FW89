/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Single owner, task context. Open waits for the BRF6150 at its power-on
 * rate. The caller owns H4 framing, including the first HCI Reset command. */
int hal_bt_open(void);
/* Only after the complete old-rate command reply, before further H4 traffic. */
int hal_bt_set_baud(uint32_t baud);
void hal_bt_close(void);
/* Queue all bytes or return a negative errno. Reopen after a transport error. */
int hal_bt_write(const uint8_t *data, size_t size, bool use_irq);
/* Nonblocking, up to size bytes. Zero means empty, negative means error. */
int hal_bt_read(uint8_t *data, size_t size);
/* Wait for count bytes, an RX error or the timeout. */
void hal_bt_wait(size_t count, unsigned timeout_ms);
/* Log the transport counters, USART1, pin and PMIC OUTPORT registers. */
void hal_bt_dump(const char *why);
