/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Single owner, task context. Open waits for the BRF6150 at its power-on
 * rate. The caller owns H4 framing, including the first HCI Reset command. */
int platform_bt_open(void);
void platform_bt_close(void);
/* Queue all bytes or return a negative errno. Reopen after a transport error. */
int platform_bt_write(const uint8_t *data, size_t size);
/* Nonblocking, up to size bytes. Zero means empty, negative means error. */
int platform_bt_read(uint8_t *data, size_t size);
/* Log the transport counters, USART1, pin and PMIC OUTPORT registers. */
void platform_bt_dump(const char *why);
