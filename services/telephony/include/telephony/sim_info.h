/* SPDX-License-Identifier: MIT */
/* The SIM card and its line for a diagnostics screen (doc/gsm.md, "SIM information"). Any thread.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <siegsm/sim_info.h>

struct telephony_sim_use {
	bool gsm_off;         /* by the user: the card isn't used, and all of it is from before */
	bool down;            /* the stack doesn't run, or its radio failed */
	bool reading;         /* telephony_sim_look() goes on */
	uint8_t registration; /* enum telephony_registration */
};

/* What is known now, without a command to the card. */
void telephony_sim_info(struct sim_info *card, struct telephony_sim_use *use);
/* Reads the card's files, all again or only those not read yet, behind the stack's own SIM jobs. 0:
 * it goes on, telephony_sim_info() tells how far; -ENETDOWN: GSM is off, or the stack is down;
 * -ENXIO: no card answers; -EBUSY: during a call. */
int telephony_sim_look(bool all);
