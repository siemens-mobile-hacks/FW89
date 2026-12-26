/* SPDX-License-Identifier: MIT */
/* How the user's choice of a network ended (fw89/system/phone.h): told over any screen, as the phone
 * may register long after Settings is left. */
#include <stdio.h>
#include <string.h>

#include <fw89/system/phone.h>

#include "ui/core.h"

void ui_network_event(void) {
	static const char *const texts[] = {[PHONE_NETWORK_CHOSEN] = "phone.chosen",
	        [PHONE_NETWORK_NONE] = "phone.none_found",
	        [PHONE_NETWORK_NOT_FOUND] = "phone.not_found",
	        [PHONE_NETWORK_REFUSED] = "phone.refused",
	        [PHONE_NETWORK_BUSY] = "phone.busy",
	        [PHONE_NETWORK_NO_SIM] = "ui.simcode_no_sim"};
	struct phone_networks now;
	char text[256];

	phone_networks(&now);
	if (now.state >= sizeof(texts) / sizeof(texts[0]) || !texts[now.state])
		return;
	const char *t = ui_tr(texts[now.state]), *at = strstr(t, "{v}");
	if (at)
		snprintf(text, sizeof(text), "%.*s%s%s", (int)(at - t), t, now.last.name, at + 3);
	else
		snprintf(text, sizeof(text), "%s", t);
	if (now.state == PHONE_NETWORK_CHOSEN) {
		ui_toast_show(text, FW89_ICON_GLOBE);
		return;
	}
	if (now.state <= PHONE_NETWORK_REFUSED) {
		size_t n = strlen(text);
		snprintf(text + n, sizeof(text) - n, "\n%s",
		        ui_tr(now.manual ? "phone.as_before" : "phone.by_itself"));
	}
	ui_error_show(text);
}
