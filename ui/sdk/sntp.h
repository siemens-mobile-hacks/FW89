/* SPDX-License-Identifier: MIT */
/* One question to an internet time server (RFC 4330). */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The answer r of n bytes to the request whose transmit timestamp was cookie, after elapsed_ns:
   0 and the time at its arrival, -EAGAIN when the server refuses (kiss-o'-death), or -EBADMSG. */
int sntp_decode(const uint8_t *r, size_t n, const uint8_t cookie[8], int64_t elapsed_ns,
        int64_t *utc_ns);
/* Asks host, up to three of its addresses. *offset_ns is UTC less CLOCK_MONOTONIC. Blocks for
   SNTP_WAIT_MS an address and for the name's lookup. */
int sntp_fetch(const char *host, uint16_t port, int64_t *offset_ns);

/* GPRS needs a second or two for one answer, more when it has to wake up first. */
#define SNTP_WAIT_MS 8000
