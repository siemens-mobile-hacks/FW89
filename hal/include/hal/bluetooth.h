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
/* Queue all bytes or return a negative errno. Reopen after -EIO: the controller didn't wake or the
 * FIFO stalled, and reads fail too. */
int hal_bt_write(const uint8_t *data, size_t size, bool use_irq);
/* Nonblocking, up to size bytes. Zero means empty, negative means error. */
int hal_bt_read(uint8_t *data, size_t size);
/* Wait for count bytes, an RX error or the timeout. */
void hal_bt_wait(size_t count, unsigned timeout_ms);
/* The same while the caller has no command without its answer and nothing to send: a BlueMoon may go to
 * sleep. It may end early. */
void hal_bt_wait_idle(size_t count, unsigned timeout_ms);
/* hal_bt_wait for the rest of a packet while a sender's sound comes in: fewer interrupts on SGOLD. */
void hal_bt_wait_sound(size_t count, unsigned timeout_ms);
/* Ends a wait, or the next one, at once. Any thread. */
void hal_bt_kick(void);
/* Around the SCCU sleep, from the idle thread with IRQ masked. False: the controller is awake or
 * a byte is on its way, no sleep. The USART stops in the sleep, so BT_RX is an external interrupt
 * until exit, and the controller's first byte wakes the phone. A BlueMoon has a line for that. */
bool hal_bt_sleep_enter(void);
void hal_bt_sleep_exit(void);
/* Log the transport counters, USART1, pin and PMIC OUTPORT registers. */
void hal_bt_dump(const char *why);
