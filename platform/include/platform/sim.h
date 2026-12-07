/* SPDX-License-Identifier: MIT */
/*
 * The SIM card on hal/sim's line (doc/hw/gsm-l1-calibration.md, "SIM"): the reset with the ATR,
 * the PPS to the card's clock rate, and T=0 command APDUs in software: the procedure byte, the
 * null bytes the card sends while it works, the status words. The stock leaves T=0 to the
 * module's hardware mode (fact 12); in software the line's byte-complete event is the only
 * timing the protocol needs, so nothing depends on the card's speed.
 *
 * Threads: one exchange at a time, under a lock; every function blocks for the card. Errors are
 * negative errno values: -ETIMEDOUT (no card answers, or the card stopped answering), -EIO (the
 * line: an overrun, a PPS the card did not echo), -ENOTSUP (an ATR in the inverse convention),
 * -EINVAL (an APDU without a header, or with more data than its P3 says).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define SIM_ATR_MAX 33u
#define SIM_APDU_MAX 261u /* header, 255 data bytes and Le */

struct sim_atr {
	uint8_t bytes[SIM_ATR_MAX];
	uint8_t len;
	uint8_t fi; /* the clock rate index of TA1 (Fi), 0 when the ATR has no TA1 */
	uint8_t di; /* the bit rate adjustment index of TA1 (Di) */
};

/* The card: the line's reset, the ATR (returned), then the PPS when the card's TA1 names a
 * rate the line can run. */
int sim_start(struct sim_atr *atr);
/* One command APDU: CLA INS P1 P2 P3 [P3 data bytes] [Le]. Case 1 (P3 0, no data) gets the
 * status; case 3 (data, no Le) sends the data and gets the status; case 2 (P3 is Le, no data)
 * gets Le bytes and the status; case 4 (data then Le) sends the data and gets the status, 61 xx
 * for the caller's GET RESPONSE, as with OsmocomBB's firmware. The answer (data, SW1, SW2) goes
 * to resp: its length, or a negative errno. */
int sim_apdu(const uint8_t *apdu, size_t len, uint8_t *resp, size_t max);
/* The card off until the next sim_start(). */
void sim_stop(void);
