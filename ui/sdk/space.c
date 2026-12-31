/* SPDX-License-Identifier: MIT */
/* One notice when /data runs low (doc/storage.md, "Low space"). */
#include <stdio.h>
#include <string.h>

#include <fw89/device.h>
#include <storaged/storaged.h>

#include "sdk_port.h"
#include "ui/core.h"

/* Under an erase block of the EL71's flash nearly every write has to reclaim one first. */
#define LOW_KIB    256u
#define ENOUGH_KIB 512u
#define FIRST_MS   20000u /* after the start */
#define ASK_MS     60000u

uint32_t ui_space_tick(void) {
	static uint32_t due = FIRST_MS;
	if (UI_SHELL_ONLY || !sdk_port_bus() || ui_power.dark)
		return UI_TICK_NONE;
	if ((int32_t)(ui_ms() - due) >= 0) {
		due = ui_ms() + ASK_MS;
		(void)bus_request(sdk_port_bus(), BUS_EP_STORAGED, STORAGED_REQ_SPACE, NULL, 0);
	}
	return ui_tick_until(due);
}

void ui_space_in(const struct bus_msg *m) {
	struct storaged_space s;
	if (m->h.kind != BUS_K_REPLY || m->h.status != 0)
		return;
	memcpy(&s, m->data, sizeof(s));
	bool low = ui_space_low();
	bool enough = s.free_kib >= (low ? ENOUGH_KIB : LOW_KIB);
	if (s.read_only || enough == !low)
		return;
	ui_space_low_set(!low);
	printf("ui: /data %s, %lu KiB free\n", low ? "has room again" : "low",
	        (unsigned long)s.free_kib);
	if (!low)
		ui_notice_show(ui_tr("ui.space_low"),
		        ui_tr(fw89_device_has_card_slot() ? "ui.space_low_text" : "ui.space_low_text_phone"));
}
