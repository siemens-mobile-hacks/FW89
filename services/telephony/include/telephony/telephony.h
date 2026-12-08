/* SPDX-License-Identifier: MIT */
#pragma once

/* Starts the telephony stack in its own thread (FW89_TELEPHONY builds only). Returns 0 or a
 * negative errno. */
int telephony_start(void);

/*
 * The registration, for the UI and apps: services/telephony publishes it on
 * BUS_TOPIC_TELEPHONY as TELEPHONY_EVT_STATUS whenever it changes.
 */
/* The same values as the Osmocom port's enum l23_registration. */
enum telephony_registration {
	TELEPHONY_OFF = 0,      /* no usable SIM, or the stack is not running */
	TELEPHONY_SEARCHING,    /* looking for a network */
	TELEPHONY_UNREGISTERED, /* a cell, but no registration (limited service, or registering) */
	TELEPHONY_REGISTERED,   /* registered on the home network */
	TELEPHONY_ROAMING,      /* registered on another network */
	TELEPHONY_PIN_REQUIRED, /* the SIM asks for its PIN before anything else */
};

struct telephony_status {
	uint8_t registration; /* enum telephony_registration */
	uint8_t signal;       /* 0 (nothing) to 4 (excellent): the bars, from the serving cell's level */
	char operator[17];    /* the network's name as it sent it, else its MCC-MNC, else "" */
};

/* TELEPHONY_REQ_PIN (services/telephony): the PIN the user typed, 4 to 8 digits. The reply is
 * 0 (queued) or -errno (-ENOTCONN, -EINVAL, -EBUSY when the SIM asks for no PIN); the card's
 * answer follows as TELEPHONY_EVT_PIN. */
struct telephony_pin {
	char pin[9];
};

/* TELEPHONY_EVT_PIN: how the card took the last PIN (its VERIFY CHV status word, seen by the
 * L1CTL bridge). */
enum telephony_pin_result_code {
	TELEPHONY_PIN_OK = 0,     /* the SIM reads on; the registration follows */
	TELEPHONY_PIN_WRONG = 1,  /* try again; tries: three less the wrong ones so far */
	TELEPHONY_PIN_BLOCKED = 2 /* the PUK is needed: not something FW89 does yet */
};

struct telephony_pin_result {
	uint8_t result; /* enum telephony_pin_result_code */
	uint8_t tries;
};

/* The registration now. Returns 0, or -ENOTCONN when the stack is not running. */
int telephony_status(struct telephony_status *out);
