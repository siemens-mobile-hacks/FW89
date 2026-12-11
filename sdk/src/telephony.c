/* SPDX-License-Identifier: MIT */
/*
 * The SIM's PIN, the calls and GSM on/off (fw89/bus.h): a TELEPHONY_REQ_PIN, _CALL or _RADIO on
 * the bus to services/telephony, which has the stack. Without a telephony build nothing answers:
 * -ENOSYS.
 */
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/types.h>

#include <bus/bus.h>
#include <telephony/telephony.h>

#include "sdk_port.h"

#define CALL_MS 500

int fw89_telephony_pin(const char *pin) {
	struct bus *b = sdk_port_bus();
	struct telephony_pin p = {{0}};
	struct bus_msg reply;
	size_t n;

	if (!b)
		return -ENOSYS;
	n = strlen(pin);
	if (n < 4 || n > 8 || strspn(pin, "0123456789") != n)
		return -EINVAL;
	memcpy(p.pin, pin, n);
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_PIN, &p, sizeof(p), &reply, CALL_MS);
	if ((ssize_t)n < 0)
		return (ssize_t)n == -ENOENT ? -ENOSYS : (int)(ssize_t)n;
	return reply.h.status;
}

static int call_request(uint8_t op, const char *text) {
	struct bus *b = sdk_port_bus();
	struct telephony_call_req c = {op, {0}};
	struct bus_msg reply;
	size_t n, len;

	if (!b)
		return -ENOSYS;
	len = text ? strlen(text) : 0;
	if (len > TELEPHONY_NUMBER_MAX)
		return -EINVAL;
	if (text)
		memcpy(c.text, text, len);
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_CALL, &c, sizeof(c), &reply, CALL_MS);
	if ((ssize_t)n < 0)
		return (ssize_t)n == -ENOENT ? -ENOSYS : (int)(ssize_t)n;
	return reply.h.status;
}

int fw89_telephony_dial(const char *number) {
	return call_request(TELEPHONY_CALL_DIAL, number);
}

int fw89_telephony_answer(void) {
	return call_request(TELEPHONY_CALL_ANSWER, NULL);
}

int fw89_telephony_reject(void) {
	return call_request(TELEPHONY_CALL_REJECT, NULL);
}

int fw89_telephony_hangup(void) {
	return call_request(TELEPHONY_CALL_HANGUP, NULL);
}

int fw89_telephony_call_clear(void) {
	return call_request(TELEPHONY_CALL_CLEAR, NULL);
}

int fw89_telephony_dtmf(const char *digits) {
	return call_request(TELEPHONY_CALL_DTMF, digits);
}

int fw89_telephony_radio(bool on) {
	struct bus *b = sdk_port_bus();
	struct telephony_radio_req r = {.on = on};
	struct bus_msg reply;
	ssize_t n;

	if (!b)
		return -ENOSYS;
	n = bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_RADIO, &r, sizeof(r), &reply, CALL_MS);
	if (n < 0)
		return n == -ENOENT ? -ENOSYS : (int)n;
	return reply.h.status;
}
