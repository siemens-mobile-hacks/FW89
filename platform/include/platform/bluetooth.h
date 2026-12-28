/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Whether this phone has a Bluetooth controller. */
bool platform_bt_present(void);
/* Single owner, task context. Open waits for the controller at its power-on
 * rate. The caller owns H4 framing, including the first HCI Reset command. */
int platform_bt_open(void);
/* Only after the complete old-rate command reply, before further H4 traffic. */
int platform_bt_set_baud(uint32_t baud);
void platform_bt_close(void);
/* Queue all bytes or return a negative errno. Reopen after a transport error. */
int platform_bt_write(const uint8_t *data, size_t size);
int platform_bt_write_polled(const uint8_t *data, size_t size);
/* Nonblocking, up to size bytes. Zero means empty, negative means error. */
int platform_bt_read(uint8_t *data, size_t size);
/* Wait for count bytes, an RX error or the timeout. */
void platform_bt_wait(size_t count, unsigned timeout_ms);
/* The same while no command waits for its answer and there is nothing to send: the controller may go to
 * sleep. It may end early. */
void platform_bt_wait_idle(size_t count, unsigned timeout_ms);
/* For the rest of a packet while a sender's sound comes in. */
void platform_bt_wait_sound(size_t count, unsigned timeout_ms);
/* Ends a wait, or the next one, at once. Any thread. */
void platform_bt_kick(void);
/* The stock's vendor commands for the controller's start, as opcode (little-endian), length and
 * parameters each, or NULL: none in this build (tools/bt_script.py). */
const uint8_t *platform_bt_script(size_t *size);
/* What the SGOLD phones' stock gives their BlueMoon at each start, from the phone's own EEPROM
 * (doc/hw/bluetooth-stock.md, "BlueMoon start"). radio has the phone's address: never log it. */
struct platform_bluemoon {
	uint8_t uart[18], radio[27];
	unsigned baud; /* what uart asks for */
	bool fc22;     /* this stock sends FC22 and FC24 after HCI Reset */
};
/* 0, -ENODEV (this phone has no BlueMoon), -ENOENT or -EINVAL (no usable record). */
int platform_bt_bluemoon(struct platform_bluemoon *out);
/* The phone's factory address from its EEPROM, in the order it is written; false: none there. It is the
 * owner's: never log it from here. */
bool platform_bt_address(uint8_t address[6]);
/* Log the transport counters, USART1, pin and PMIC OUTPORT registers. */
void platform_bt_dump(const char *why);
