/* SPDX-License-Identifier: MIT */
/*
 * SieGSM's PPS for SGOLD (third_party/siegsm/platform/sim/pps.h): always the default rate, 372
 * clocks per ETU. At the fast rates a byte comes every 120 us, and at the start other drivers hold
 * interrupts longer: the owner's CX70 lost bytes until the card was reset to the default rate
 * (2026-12-22). A card that names a rate gets FF 00 FF, the stock's own request for the default.
 */
/* The staged kernel tree has SieGSM beside platform/ (tools/fw89.py). */
#include "../../siegsm/platform/sim/pps.h"

void sim_pps_plan(bool has_ta1, uint8_t ta1, uint8_t *tries, struct sim_pps *out) {
	*out = (struct sim_pps){0};
	if (!has_ta1 || ta1 == 0x01u || ta1 == 0x11u)
		return;
	out->len = 3;
	out->req[0] = out->req[2] = 0xFF;
	if (*tries < UINT8_MAX)
		(*tries)++;
}

unsigned int sim_pps_echo_len(const uint8_t *echo) {
	if (echo[0] != 0xFF)
		return 0;
	return (echo[1] & 0x10) != 0 ? 4u : 3u;
}

int sim_pps_rate(const struct sim_pps *sent, const uint8_t *echo, unsigned int len) {
	(void)sent;
	return len == 3u && echo[0] == 0xFF && echo[2] == (echo[0] ^ echo[1]) && (echo[1] & 0x0F) == 0
	               ? SIMHW_RATE_372
	               : -1;
}
