/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PAN_FRAME 1514u

/* IPv4 addresses as host-order integers. */
struct pan_lease {
	uint32_t address, mask, router, dns, server, seconds;
};

int pan_net_open(const uint8_t mac[6], const struct pan_lease *lease);
void pan_net_close(void);
/* -EINVAL, and the frame stays, when capacity is too small for it. */
int pan_net_read(uint8_t *frame, size_t capacity);
/* -EAGAIN: a reply of the stack's takes the slot until pan_net_read() has it. */
int pan_net_write(const uint8_t *frame, size_t len);
uint64_t pan_net_time_ms(void);
/* Shared I/O buffers available for TCP read-ahead, excluding the reserve. */
unsigned pan_net_buffers(void);

/* The ADB worker polls the nonblocking TAP fd itself. Close only after a
 * successful open, in the same task group. */
int adb_net_open(void);
void adb_net_close(void);
