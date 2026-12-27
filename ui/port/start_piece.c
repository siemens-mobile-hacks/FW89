/* SPDX-License-Identifier: MIT */
#include "start_piece.h"

#include <syslog.h>

#include <platform/start_piece.h>

#include "ui/core.h"

void ui_start_piece(void) {
	unsigned needed, number = platform_start_piece(&needed);
	if (number >= needed) {
		syslog(LOG_INFO, "start: Start %u\n", number);
		return;
	}
	syslog(LOG_WARNING, "start: Start %u, this firmware wants %u (doc/sgold-start.md)\n", number, needed);
	ui_notice_show(ui_tr("start.title"), ui_tr("start.text"));
}
