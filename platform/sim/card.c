/* SPDX-License-Identifier: MIT */
/*
 * The SIM card's protocol in software on hal/sim's byte-synchronous line (platform/sim.h). The
 * sequences are the stock's (doc/hw/gsm-l1-calibration.md facts 11-13): reset, the ATR, the PPS
 * FF 10 <TA1> <PCK> when TA1 names a rate, then BRF = Fi / Di / 4. T=0 follows ISO 7816-3
 * section 10: after the five header bytes the card answers with the procedure byte, INS for all
 * the remaining data, ~INS for one byte, anything else for the status.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/sim.h>
#include <platform/sim.h>

/* Timeouts in ETUs: the ATR's first byte comes within 40 000 to 80 000 clocks (12 to 25 ms at
 * 3.25 MHz); the card's first byte after a command or data within the work waiting time, for
 * which the standard's maximum is about 2 s at the default rate; a byte in a block within a few
 * ETU, generously. Null bytes (0x60) extend the wait, bounded by WORK_MAX_US. */
#define ATR_FIRST_US  30000u
#define ATR_BYTE_US   5000u
#define PPS_US        10000u
#define ANSWER_US     2000000u
#define BYTE_US       20000u
#define WORK_MAX_US   10000000u

static hal_mutex_t lock;
static bool lock_ready, up;
static unsigned int etu_us;

static void lock_take(void) {
	if (!lock_ready) {
		hal_mutex_init(&lock);
		lock_ready = true;
	}
	hal_mutex_lock(&lock);
}

/* ---- the ATR ---- */

static const uint16_t FI[] = {372, 372, 558, 744, 1116, 1488, 1864, 0, 0, 512, 768, 1024, 1536, 2048, 0, 0};
static const uint8_t DI[] = {0, 1, 2, 4, 8, 16, 32, 0, 12, 20, 0, 0, 0, 0, 0, 0};

static int atr_read(struct sim_atr *atr) {
	bool tck = false, first = true;
	uint8_t y, k, ts, t0;
	int ret;

	ret = hal_sim_receive(&ts, ATR_FIRST_US);
	if (ret != 0)
		return ret;
	if (ts != 0x3Bu)
		return -ENOTSUP;
	ret = hal_sim_receive(&t0, ATR_BYTE_US);
	if (ret != 0)
		return ret;
	atr->bytes[0] = ts;
	atr->bytes[1] = t0;
	atr->len = 2;
	y = t0 >> 4;
	k = t0 & 0x0Fu;
	while (y != 0 && atr->len + 4u <= SIM_ATR_MAX) {
		uint8_t ta = 0, tb = 0, tc = 0, td = 0;

		if ((y & 1u) != 0) {
			ret = hal_sim_receive(&ta, ATR_BYTE_US);
			if (ret != 0)
				return ret;
			atr->bytes[atr->len++] = ta;
		}
		if ((y & 2u) != 0) {
			ret = hal_sim_receive(&tb, ATR_BYTE_US);
			if (ret != 0)
				return ret;
			atr->bytes[atr->len++] = tb;
		}
		if ((y & 4u) != 0) {
			ret = hal_sim_receive(&tc, ATR_BYTE_US);
			if (ret != 0)
				return ret;
			atr->bytes[atr->len++] = tc;
		}
		if ((y & 8u) != 0) {
			ret = hal_sim_receive(&td, ATR_BYTE_US);
			if (ret != 0)
				return ret;
			atr->bytes[atr->len++] = td;
			tck = tck || (td & 0x0Fu) == 15u;
			y = td >> 4;
		} else {
			y = 0;
		}
		/* The first group's TA1 is the clock rate and bit rate the card wants. */
		if (first && (t0 & 0x10u) != 0) {
			atr->fi = ta >> 4;
			atr->di = ta & 0x0Fu;
		}
		first = false;
	}
	for (uint8_t i = 0; i < k && atr->len < SIM_ATR_MAX; i++) {
		ret = hal_sim_receive(&atr->bytes[atr->len], ATR_BYTE_US);
		if (ret != 0)
			return ret;
		atr->len++;
	}
	if (tck && atr->len < SIM_ATR_MAX) {
		ret = hal_sim_receive(&atr->bytes[atr->len], ATR_BYTE_US);
		if (ret != 0)
			return ret;
		atr->len++;
	}
	return 0;
}

/* The PPS: FF, PPS0 (PPS1 only), PPS1 (the card's TA1), PCK. Returns 0 when the card echoed it. */
static int pps(const struct sim_atr *atr) {
	uint8_t req[4] = {0xFF, 0x10, atr->bytes[2], 0};
	uint8_t c;
	int ret;

	for (unsigned int i = 0; i < 3; i++)
		req[3] ^= req[i];
	for (unsigned int i = 0; i < 4; i++) {
		ret = hal_sim_send(req[i], PPS_US);
		if (ret != 0)
			return ret;
	}
	for (unsigned int i = 0; i < 4; i++) {
		ret = hal_sim_receive(&c, PPS_US);
		if (ret != 0)
			return ret;
		if (c != req[i])
			return -EIO;
	}
	return 0;
}

int sim_start(struct sim_atr *atr) {
	unsigned int clocks = HAL_SIM_ETU_DEFAULT;
	int ret;

	lock_take();
	up = false;
	hal_sim_init();
	hal_sim_reset();
	/* No memset in the bare builds: clear the ATR by hand. */
	for (unsigned int i = 0; i < SIM_ATR_MAX; i++)
		atr->bytes[i] = 0;
	atr->len = atr->fi = atr->di = 0;
	etu_us = hal_sim_etu_us();
	ret = atr_read(atr);
	if (ret == 0 && atr->fi < 16 && atr->di < 16 && FI[atr->fi] != 0 && DI[atr->di] != 0 &&
	    FI[atr->fi] / DI[atr->di] != HAL_SIM_ETU_DEFAULT) {
		/* The card wants another rate: ask for it; at its refusal the default stays. */
		if (pps(atr) == 0) {
			clocks = FI[atr->fi] / DI[atr->di];
			hal_sim_etu(clocks);
			etu_us = hal_sim_etu_us();
		}
	}
	up = ret == 0;
	hal_mutex_unlock(&lock);
	return ret;
}

void sim_stop(void) {
	lock_take();
	up = false;
	hal_sim_off();
	hal_mutex_unlock(&lock);
}

/* ---- T=0 ---- */

static int get(uint8_t *b, uint32_t timeout_us) {
	return hal_sim_receive(b, timeout_us);
}

static int put(uint8_t b) {
	return hal_sim_send(b, (uint32_t)etu_us * 20u);
}

int sim_apdu(const uint8_t *apdu, size_t len, uint8_t *resp, size_t max) {
	uint64_t work_start, now;
	size_t out = 0;
	unsigned int tx_rem, rx_rem;
	uint8_t ins, b, sw1, sw2;
	int ret;

	/* Case 1 and 2: the header alone. Case 3: P3 data bytes. Case 4: those and Le. */
	if (len < 5 || len > SIM_APDU_MAX || (len != 5u && len != 5u + apdu[4] &&
	    len != 5u + apdu[4] + 1u) || (len != 5u && apdu[4] == 0))
		return -EINVAL;
	if (!up)
		return -ENOTCONN;
	lock_take();

	ins = apdu[1];
	/* The header, then data to send (cases 3 and 4) or data to expect (case 2). */
	for (unsigned int i = 0; i < 5; i++) {
		ret = put(apdu[i]);
		if (ret != 0)
			goto out;
	}
	tx_rem = len > 5u + apdu[4] || (apdu[4] != 0 && len == 5u + apdu[4]) ? apdu[4] : 0;
	rx_rem = len == 5u ? apdu[4] : 0;
	work_start = hal_time_us();
	for (;;) {
		ret = get(&b, ANSWER_US);
		if (ret != 0)
			goto out;
		now = hal_time_us();
		if (b == 0x60) {
			/* Null byte: the card is working. */
			if (now - work_start < WORK_MAX_US)
				continue;
			ret = -ETIMEDOUT;
			goto out;
		}
		if (b == ins) {
			work_start = now;
			while (tx_rem > 0) {
				ret = put(apdu[5 + apdu[4] - tx_rem]);
				if (ret != 0)
					goto out;
				tx_rem--;
			}
			while (rx_rem > 0) {
				if (out + 2u >= max) {
					ret = -ENOSPC;
					goto out;
				}
				ret = get(resp + out, BYTE_US);
				if (ret != 0)
					goto out;
				out++;
				rx_rem--;
			}
			continue;
		}
		if (b == (uint8_t)~ins) {
			work_start = now;
			if (tx_rem > 0) {
				ret = put(apdu[5 + apdu[4] - tx_rem]);
				if (ret != 0)
					goto out;
				tx_rem--;
			} else if (rx_rem > 0) {
				if (out + 2u >= max) {
					ret = -ENOSPC;
					goto out;
				}
				ret = get(resp + out, BYTE_US);
				if (ret != 0)
					goto out;
				out++;
				rx_rem--;
			}
			continue;
		}
		/* The status: SW1 came, SW2 follows. */
		sw1 = b;
		ret = get(&sw2, BYTE_US);
		if (ret != 0)
			goto out;
		if (out + 2u > max) {
			ret = -ENOSPC;
			goto out;
		}
		resp[out++] = sw1;
		resp[out++] = sw2;
		ret = (int)out;
		goto out;
	}
out:
	hal_mutex_unlock(&lock);
	return ret;
}
