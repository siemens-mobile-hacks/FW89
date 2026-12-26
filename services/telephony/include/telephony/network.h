/* SPDX-License-Identifier: MIT */
/* The access point and the user's choice of a network (doc/gsm.md). Any thread. Errors are negative errno
 * values. fw89/system/phone.h has the same for the apps. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TELEPHONY_ACCESS_NAME   64
#define TELEPHONY_ACCESS_SECRET 48

struct telephony_access {
	char name[TELEPHONY_ACCESS_NAME];
	char user[TELEPHONY_ACCESS_SECRET], password[TELEPHONY_ACCESS_SECRET]; /* "" without */
};

/* What data sessions use. 1: set by the user, 0: the default. */
int telephony_access_get(struct telephony_access *out);
/* Kept and used at once: a running session starts again. NULL: the default. -EINVAL: no such name. */
int telephony_access_set(const struct telephony_access *a);

/* enum l23_network_state */
enum telephony_network_state {
	TELEPHONY_NETWORK_IDLE,
	TELEPHONY_NETWORK_SEARCHING,
	TELEPHONY_NETWORK_LIST, /* telephony_network_get(), until a choice, a cancel or three minutes */
	TELEPHONY_NETWORK_TRYING,
	/* How it ended */
	TELEPHONY_NETWORK_CHOSEN,
	TELEPHONY_NETWORK_NONE,
	TELEPHONY_NETWORK_NOT_FOUND,
	TELEPHONY_NETWORK_REFUSED,
	TELEPHONY_NETWORK_BUSY,
	TELEPHONY_NETWORK_NO_SIM,
};

#define TELEPHONY_NETWORK_NAME 73

struct telephony_network {
	uint16_t mcc, mnc;
	bool three_digits;
	bool forbidden; /* it refused this SIM before */
	uint8_t signal; /* 0 to 4 */
	char name[TELEPHONY_NETWORK_NAME];
};

struct telephony_networks {
	uint8_t state; /* enum telephony_network_state */
	bool manual;
	uint8_t found;
	struct telephony_network last; /* the one the state is about, from TELEPHONY_NETWORK_TRYING on */
};

/* -ENETDOWN while GSM is off. The rest is told by telephony_networks(), and TELEPHONY_EVT_NETWORK by every change. */
int telephony_network_search(void);
int telephony_network_choose(const struct telephony_network *n);
int telephony_network_automatic(void);
int telephony_network_cancel(void);
void telephony_networks(struct telephony_networks *out);
int telephony_network_get(unsigned index, struct telephony_network *out);
