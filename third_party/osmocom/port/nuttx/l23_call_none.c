/* SPDX-License-Identifier: MIT */
/*
 * The calls API (api/osmo_l23_call.h) for a build without the mobile app: the modem app has no
 * MNCC handler (its calls are the mobile app's, l23_call.c), so every request says that no app
 * takes calls and the status stays "not connected". services/telephony links the same either
 * way.
 */
#include <errno.h>

#include "osmo_l23_call.h"

void osmo_l23_call_init(void) {
}

int osmo_l23_call_status(struct l23_call *out) {
	(void)out;
	return -ENOTCONN;
}

int osmo_l23_call_dial(const char *number) {
	(void)number;
	return -ENOTCONN;
}

int osmo_l23_call_answer(void) {
	return -ENOTCONN;
}

int osmo_l23_call_hangup(void) {
	return -ENOTCONN;
}

int osmo_l23_call_reject(void) {
	return -ENOTCONN;
}

int osmo_l23_call_clear(void) {
	return -ENOTCONN;
}

int osmo_l23_call_dtmf(const char *digits) {
	(void)digits;
	return -ENOTCONN;
}
