/* SPDX-License-Identifier: MIT */
/* The speed of a transfer over its last seconds, and the time it still needs, as text. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_RATE_SAMPLES 9 /* one a second */

/* All zero: a new transfer. */
struct fw89_rate {
	uint32_t at[FW89_RATE_SAMPLES], bytes[FW89_RATE_SAMPLES];
	uint8_t count, last;
};

/* BYTES have arrived by NOW, in fw89_uptime_ms(). Call it at least once a second, also while nothing
 * arrives; more often does no harm. */
void fw89_rate_add(struct fw89_rate *rate, uint32_t now, uint32_t bytes);

/* "12 KB/s, ~4:05" in the interface language, on one line of the progress dialog of every screen. Without
 * LEFT, the bytes still to come, the speed alone; "" in the first two seconds and while nothing arrives. */
void fw89_rate_text(const struct fw89_rate *rate, uint32_t left, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
