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
};

struct telephony_status {
	uint8_t registration; /* enum telephony_registration */
	uint8_t signal;       /* 0 (nothing) to 4 (excellent): the bars, from the serving cell's level */
	char operator[17];    /* the network's name as it sent it, else its MCC-MNC, else "" */
};

/* The registration now. Returns 0, or -ENOTCONN when the stack is not running. */
int telephony_status(struct telephony_status *out);
