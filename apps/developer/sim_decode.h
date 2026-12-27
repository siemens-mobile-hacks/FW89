/* SPDX-License-Identifier: MIT */
/* What the SIM card's bytes mean (GSM 11.11, ISO 7816-3), without the UI:
 * test/host/apps/test_sim_decode.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/system/sim.h>

/* Swapped digits up to the first F, from digit skip on. */
void sim_digits(const uint8_t *bcd, unsigned bytes, unsigned skip, char *out, size_t size);
/* An alpha field (SPN): the default alphabet, or UCS-2 behind 80, in UTF-8. */
void sim_name(const uint8_t *field, unsigned bytes, char *out, size_t size);
/* "262-01" or "310-410" from the three bytes of a network; false for an empty place. */
bool sim_network(const uint8_t plmn[3], char out[8]);
/* The home network from an IMSI's digits: mnc_digits 2 or 3, 0 when the card doesn't tell (then
 * taken as 2). false for a short IMSI. */
bool sim_home(const char *imsi, unsigned mnc_digits, char out[8]);

struct sim_atr_facts {
	bool whole; /* every byte that the ATR announces is there */
	bool inverse;
	uint16_t protocols; /* a bit for each T= named; T=0 when none is */
	uint16_t f, d;      /* the speed offered: d bits in f clocks; 372 and 1 when none is */
	uint8_t classes;    /* bit 0 5 V, 1 3 V, 2 1.8 V; 0 not told */
};
bool sim_atr_read(const uint8_t *atr, unsigned len, struct sim_atr_facts *out);

/* EF-SST's service N: 0 not there, 1 there but switched off, 3 on. */
unsigned sim_service(const struct fw89_sim_info *i, unsigned n);
/* "READ BINARY"; NULL for a command that isn't known. */
const char *sim_command(uint8_t ins);
/* "IMSI"; NULL. */
const char *sim_file(uint16_t file);
/* The string that explains a status word ("developer.sim_sw_..."), NULL. */
const char *sim_word(uint16_t sw);

/* How the card is, for the line on top; the worst that holds. */
enum sim_state {
	SIM_WORKS,
	SIM_NOT_STARTED,
	SIM_LOST, /* stopped answering at lost_s */
	SIM_NO_SUPPLY,
	SIM_LINE_LOW, /* nothing answers, and the line has no supply (doc/hw/sim.md, "Diagnostics") */
	SIM_NO_CARD,  /* nothing answers */
	SIM_GARBLED,  /* something answers, but not as a card should */
	SIM_REFUSED_SPEED,
	SIM_DEAD,    /* PUK blocked */
	SIM_BLOCKED, /* PIN blocked, the PUK is asked for */
	SIM_ASKS_PIN,
};
enum sim_state sim_state(const struct fw89_sim_info *i);

/* How the line has worked. */
enum sim_line {
	SIM_LINE_UNUSED,
	SIM_LINE_CLEAN,
	SIM_LINE_RESENT,   /* only bytes or memory writes that were repeated by themselves */
	SIM_LINE_FAULTS,   /* the card reported faults of its own */
	SIM_LINE_REPAIRED, /* commands failed, and all went through after a reset */
	SIM_LINE_BACK,     /* it had stopped answering, and came back */
	SIM_LINE_FAILED,   /* some never went through */
};
enum sim_line sim_line(const struct fw89_sim_info *i);
