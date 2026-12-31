/* SPDX-License-Identifier: MIT */
/* The access point and the user's choice of a network, for Settings (doc/gsm.md). Not in SGOLD images. Any thread. Errors are negative errno values. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PHONE_ACCESS_NAME   64
#define PHONE_ACCESS_SECRET 48

struct phone_access {
	char name[PHONE_ACCESS_NAME];
	char user[PHONE_ACCESS_SECRET], password[PHONE_ACCESS_SECRET]; /* "" without */
};

/* What data sessions use. 1: set by the user, 0: the default. */
int phone_access_get(struct phone_access *out);
/* Kept and used at once: a running session starts again. NULL: the default. -EINVAL: no such name. */
int phone_access_set(const struct phone_access *a);

enum phone_network_state {
	PHONE_NETWORK_IDLE,
	PHONE_NETWORK_SEARCHING,
	PHONE_NETWORK_LIST, /* phone_network_get(), until a choice, a cancel or three minutes */
	PHONE_NETWORK_TRYING,
	/* How it ended */
	PHONE_NETWORK_CHOSEN,
	PHONE_NETWORK_NONE,
	PHONE_NETWORK_NOT_FOUND,
	PHONE_NETWORK_REFUSED,
	PHONE_NETWORK_BUSY,
	PHONE_NETWORK_NO_SIM,
};

#define PHONE_NETWORK_NAME 73

struct phone_network {
	uint16_t mcc, mnc;
	bool three_digits;
	bool forbidden; /* it refused this SIM before */
	uint8_t signal; /* 0 to 4 */
	char name[PHONE_NETWORK_NAME];
};

struct phone_networks {
	uint8_t state; /* enum phone_network_state */
	bool manual;
	uint8_t found;
	struct phone_network last; /* the one the state is about, from PHONE_NETWORK_TRYING on */
};

/* -ENETDOWN while GSM is off. The rest is told by phone_networks(), and FW89_EVENT_NETWORK by every change. */
int phone_network_search(void);
int phone_network_choose(const struct phone_network *n);
int phone_network_automatic(void);
int phone_network_cancel(void);
void phone_networks(struct phone_networks *out);
int phone_network_get(unsigned index, struct phone_network *out);
