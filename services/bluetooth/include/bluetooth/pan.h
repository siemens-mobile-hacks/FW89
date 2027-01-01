/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* One worker owns one configured L2CAP channel (PSM 0x000f).
 * Addresses are six bytes in HCI order. Request a local MTU of 1691.
 * A negative result ends the session. Always stop on disconnect. */
int bt_pan_start(const uint8_t local[6], const uint8_t remote[6], uint16_t peer_mtu);
int bt_pan_host(const uint8_t local[6], const uint8_t remote[6], uint16_t mtu, int reverse);
int bt_pan_receive(const uint8_t *sdu, size_t len);
/* Call regularly when L2CAP can accept the next complete SDU.
 * Returns the byte count of one packet, or zero when idle. */
int bt_pan_next(uint8_t *out, size_t capacity);
/* Returns 1 and a dotted address after DHCP, or 0 while pending. */
int bt_pan_ipv4(char out[16]);
void bt_pan_stop(void);
#ifdef FW89_DIAGNOSTICS
/* Called even when the controller has no transmit credits. */
void bt_pan_trace(unsigned credits);
#endif

void bt_pan_addresses(char peer[16], char gateway[16]);
