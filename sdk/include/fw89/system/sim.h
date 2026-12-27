/* SPDX-License-Identifier: MIT */
/*
 * The SIM card and how its line has worked since the switch-on, for FW89's own Developer app
 * (doc/gsm.md, "SIM information"). Not part of the SDK's table of exports, like the other headers
 * here. The ICCID and the IMSI in it are the user's personal data: never print them, the console's
 * lines go into the log.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The card's files, as they are coded there (GSM 11.11 section 10). */
enum fw89_sim_item {
	FW89_SIM_ICCID,
	FW89_SIM_IMSI,
	FW89_SIM_PHASE,
	FW89_SIM_SERVICES,
	FW89_SIM_OPERATOR,
	FW89_SIM_LANGUAGES,
	FW89_SIM_ADMIN,         /* byte 3: the MNC's digits */
	FW89_SIM_LOCATION,      /* the area (5 bytes), a time, the status */
	FW89_SIM_ROUTING,       /* the routing area (6), the status */
	FW89_SIM_PREFERRED,     /* 3 bytes a network */
	FW89_SIM_PREFERRED_ACT, /* 5 bytes a network */
	FW89_SIM_FORBIDDEN,     /* 3 bytes a network */
	FW89_SIM_SEARCH,        /* 6 minutes each */
	FW89_SIM_ITEMS
};

enum fw89_sim_list {
	FW89_SIM_CONTACTS,
	FW89_SIM_SMS,
	FW89_SIM_FIXED,   /* fixed dialling's */
	FW89_SIM_OWN,     /* the user's own */
	FW89_SIM_SERVICE, /* the operator's */
	FW89_SIM_DIALLED, /* the last ones */
	FW89_SIM_LISTS
};

struct fw89_sim_list_use {
	uint8_t places; /* 0: not known */
	uint8_t read;   /* of them */
	uint8_t used;   /* of those read */
	uint8_t unread; /* of the messages in use */
	bool absent;    /* the card has no such file */
};

enum fw89_sim_fault {
	FW89_SIM_FAULT_TIMEOUT = 1,
	FW89_SIM_FAULT_LINE,
	FW89_SIM_FAULT_STATUS, /* the card's own word for a fault */
	FW89_SIM_FAULT_CODE,   /* a PIN or PUK refused */
	FW89_SIM_FAULT_START,  /* state */
};

/* How the last start of the card ended. */
enum fw89_sim_start {
	FW89_SIM_NOT_STARTED,
	FW89_SIM_STARTED,
	FW89_SIM_NO_ANSWER,
	FW89_SIM_ANSWER_CUT,
	FW89_SIM_BAD_ANSWER,
	FW89_SIM_ONLY_PARITY,
	FW89_SIM_LINE_FAILED,
	FW89_SIM_SPEED_REFUSED,
};

struct fw89_sim_failure {
	uint32_t at_s;
	uint16_t file, sw;
	uint8_t fault, ins, state;
	uint8_t repaired; /* 0 not, 1 repeated successfully, 2 still being repeated */
};

struct fw89_sim_answer {
	uint16_t sw, file, count;
	uint8_t ins;
};

enum {
	FW89_SIM_ATR_MAX = 33,
	FW89_SIM_ANSWERS = 20,
	FW89_SIM_FAILURES = 16,
};

struct fw89_sim_info {
	/* The phone */
	bool gsm_off;    /* by the user: what follows is from before */
	bool down;       /* the GSM stack doesn't run */
	bool reading;    /* fw89_sim_read() goes on */
	bool registered; /* on a network */
	bool pin_asked;  /* the stack waits for the PIN */
	uint32_t now_s;  /* seconds since the switch-on, as all the times here */

	/* The card's last start */
	uint8_t start; /* enum fw89_sim_start */
	uint8_t attempts;
	uint8_t atr[FW89_SIM_ATR_MAX], atr_len;
	bool pps;     /* a PPS was exchanged */
	uint16_t etu; /* clocks a bit */
	bool supply_failed;
	bool line_low;          /* the line wasn't high while the card was held in reset */
	uint32_t first_byte_us; /* from the reset's end; 0: none came */
	uint32_t starts;

	/* The card, as siegsm/sim_info.h has it */
	bool up, seen, pin_open, clock_stopped;
	uint8_t have[FW89_SIM_ITEMS]; /* bytes known, 0: not read */
	uint8_t missing[(FW89_SIM_ITEMS + 7) / 8];
	uint8_t iccid[10], imsi[9], phase, services[16], operator[17], languages[8], admin[4];
	uint8_t location[7], routing[7], preferred[96], preferred_act[60], forbidden[12], search;
	int8_t contacts_valid, barred_valid, usim; /* -1: not known */
	bool directory;
	uint8_t characteristics, codes[4];
	struct fw89_sim_list_use lists[FW89_SIM_LISTS];
	uint32_t read_s;

	/* The line since the switch-on */
	uint32_t commands, sent, received, answered, slowest_us, nulls;
	uint64_t answer_us;
	uint8_t slowest_ins;
	uint16_t slowest_file;
	uint32_t timeouts, line_errors, failed, repaired, troubles, memory_retries;
	uint32_t resets_timeout, resets_line, failed_starts, parity, overruns, clock_stops;
	uint32_t lost, lost_s, back_s;
	uint32_t toolkit_commands, toolkit_messages, refreshes;
	uint32_t other_answers, failures;
	struct fw89_sim_answer answers[FW89_SIM_ANSWERS]; /* count 0: free */
	struct fw89_sim_failure last[FW89_SIM_FAILURES];  /* the newest first */
};

/* What is known now, without a command to the card. 0, or -ENODEV: FW89 doesn't use this phone's
 * card (the SGOLD phones but the CX70, and RAM-boot images of them). */
int fw89_sim_info(struct fw89_sim_info *out);
/* Reads the card's files, all again or only those that nobody has read yet, behind everything else
 * that waits for the card. 0: it goes on; -ENETDOWN: GSM is off; -ENXIO: no card answers; -EBUSY:
 * during a call; -ENODEV as above. */
int fw89_sim_read(bool all);
