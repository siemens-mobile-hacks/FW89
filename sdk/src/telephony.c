/* SPDX-License-Identifier: MIT */
/*
 * The SIM's PIN (fw89/bus.h): a TELEPHONY_REQ_PIN on the bus to services/telephony, which has
 * the stack. Without a telephony build nothing answers: -ENOSYS.
 */
#include <errno.h>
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
