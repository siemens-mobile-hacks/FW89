/* SPDX-License-Identifier: MIT */
/* The memory card's format, done by storaged (fw89/system/card.h). */
#include <errno.h>
#include <string.h>

#include <fw89/system/card.h>
#include <storaged/storaged.h>

#include "sdk_port.h"

int fw89_card_format(void) {
	struct bus_msg reply;
	if (!sdk_port_bus())
		return -ENODEV;
	int ret = bus_call(sdk_port_bus(), BUS_EP_STORAGED, STORAGED_REQ_FORMAT, NULL, 0, &reply, 1000);
	return ret < 0 ? ret : reply.h.status;
}

void fw89_card_format_get(struct fw89_card_format *out) {
	/* Without an answer it may still run: the caller asks again. */
	static struct storaged_format last;
	struct bus_msg reply;
	if (sdk_port_bus() &&
	        bus_call(sdk_port_bus(), BUS_EP_STORAGED, STORAGED_REQ_FORMAT_AT, NULL, 0, &reply,
	                200) >= (int)sizeof(last) &&
	        reply.h.status == 0)
		memcpy(&last, reply.data, sizeof(last));
	else
		last.busy = true;
	*out = (struct fw89_card_format){last.busy, last.percent, last.error};
}
