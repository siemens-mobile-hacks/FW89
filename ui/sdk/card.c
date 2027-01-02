/* SPDX-License-Identifier: MIT */
/* The memory card (fw89/system/card.h): why it is missing, and its format, done by storaged. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/system/card.h>
#include <fw89/system/usb.h>
#include <storaged/storaged.h>

#include "sdk_port.h"
#include "ui/core.h"

const char *fw89_card_missing(bool named, const char **hint) {
	const char *why = NULL, *help = NULL;
	if (fw89_card_get_state() == FW89_CARD_FAILED) {
		why = named ? "files.card_failed_short" : "files.card_failed";
		help = "files.card_failed_hint";
	} else if (fw89_card_get_state() != FW89_CARD_MOUNTED) {
		bool pc = fw89_usb_has_card();
		why = pc ? "usb.card" : named ? "files.not_inserted" : "files.no_card";
		help = pc ? "usb.card_hint" : "files.no_card_hint";
	}
	if (hint)
		*hint = help ? ui_tr(help) : NULL;
	return why ? ui_tr(why) : NULL;
}

void fw89_card_missing_show(void) {
	char text[256];
	const char *hint, *why = fw89_card_missing(false, &hint);
	if (!why)
		return;
	if (fw89_card_get_state() == FW89_CARD_NONE && !fw89_usb_has_card()) {
		ui_toast_show(ui_tr("files.insert_card"), FW89_ICON_SIM_CARD);
		return;
	}
	snprintf(text, sizeof(text), "%s\n%s", why, hint);
	ui_error_show(text);
}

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
