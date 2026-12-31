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
	uint8_t iccid[10], imsi[9], phase, services[16], operator_name[17], languages[8], admin[4];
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

#include <fw89/bus.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Gives the SIM its PIN while fw89_status.registration is FW89_REG_PIN_REQUIRED: 4 to 8 digits.
   Returns 0 when the stack took it, -ENOSYS without a telephony build, -EINVAL for a bad PIN,
   -EBUSY when the SIM asks for none; the card's answer follows as FW89_SYSTEM_EVENT_SIM_PIN. */
int fw89_sim_enter_pin(const char *pin);

/* Gives a SIM whose PIN is blocked its PUK, 8 digits, and the PIN that takes the old one's place.
   Every wrong PUK costs a try, and after the last (usually the tenth) the SIM is unusable for
   good: call it only for what the user typed, once. The errors are fw89_sim_enter_pin()'s, and
   -EPERM when the PIN isn't blocked or no try is left. The answer follows as FW89_SYSTEM_EVENT_SIM_PUK:
   FW89_PIN_OK, FW89_PIN_WRONG (tries: PUK tries left, 0 unknown), FW89_PIN_BLOCKED (unusable for
   good) or FW89_PIN_ERROR (tries as well). FW89_PIN_ASKED tells the tries of a SIM that is blocked. (SDK 0.73) */
int fw89_sim_unblock_pin(const char *puk, const char *new_pin);

/* now is the code the SIM knows, next the one that takes its place (4 to 8 digits; NULL for PIN_ON
   and PIN_OFF). A wrong one costs a try, so call it only for what the user typed, once. Returns 0
   when the SIM gets it: its answer follows as FW89_SYSTEM_EVENT_SIM_CODE. -EINVAL: lengths or digits. -EBUSY:
   the SIM asks for its PIN, or another code is on its way. -EPERM: the SIM would refuse it whatever
   the code (the PIN is off or on already, no try left): fw89_sim_get_lock_state() tells. -ENODEV
   without a SIM, -ENETDOWN with GSM off, -ENOSYS without a telephony build. FW89_PIN_BLOCKED for the
   PIN makes the SIM ask for its PUK, as after a start. */
int fw89_sim_change_code(enum fw89_sim_code op, const char *now, const char *next);

/* 0, or an error of fw89_sim_change_code(). */
#define FW89_STRUCT_V_SIM_LOCK 1
struct fw89_sim_lock {
	int8_t pin_on; /* 1: the SIM asks for the PIN at its start */
	int8_t pin_tries, puk_tries, pin2_tries, puk2_tries; /* left; 0: blocked */
	int8_t fdn; /* 1: fixed dialling is on: calls, SMS and codes only to the SIM's own list, others
	               are refused with -EACCES, and with -EAGAIN until the list is read */
};

int fw89_sim_get_lock_state(struct fw89_sim_lock *out);

/* Fixed dialling's list on the SIM: its places, taken or free, also while it is off (SDK 0.79).
   -EAGAIN: the SIM is still being read. -ENOTSUP: it has no fixed dialling. Or -EBUSY, -ENODEV,
   -ENETDOWN and -ENOSYS as for fw89_sim_change_code(). */
int fw89_sim_fixed_dialing_count(void);

/* Place 1 and up: 0, or 1 when the number's end is missing and the entry allows nothing. number: "+" in
   front of an international one, digits, * and #, and ? for any digit; "" when the place is free. All
   numbers that begin with it are allowed. -EINVAL: no such place. -EIO: the SIM couldn't tell. */
int fw89_sim_fixed_dialing_get_entry(unsigned place, char name[FW89_FDN_NAME], char number[FW89_FDN_NUMBER]);

/* Turn it on or off, and change a place ("" as number frees it). pin2, 4 to 8 digits, is what the user
   just typed: it goes to the SIM once, and a wrong one costs a try. The SIM remembers a right one until
   it is reset, so further changes can pass NULL. After 0, FW89_SYSTEM_EVENT_SIM_CODE tells the end: FW89_PIN_OK;
   FW89_PIN_WRONG and FW89_PIN_BLOCKED with PIN2's tries, after NULL without one lost: ask for PIN2; or
   FW89_PIN_ERROR, the SIM refused or didn't answer, and the list is read again.
   -EINVAL: pin2, the place or the number. -EPERM: it is so already, or PIN2 is blocked. -EBUSY: another
   change is on its way. -E2BIG: more than 20 digits. -ENAMETOOLONG: no room for the name, whose size
   the SIM sets (often 14 Latin or 11 Cyrillic letters). Or an error of fw89_sim_fixed_dialing_count(). */
int fw89_sim_fixed_dialing_set_enabled(bool on, const char *pin2);

int fw89_sim_fixed_dialing_set_entry(unsigned place, const char *name, const char *number, const char *pin2);

#ifdef __cplusplus
}
#endif
