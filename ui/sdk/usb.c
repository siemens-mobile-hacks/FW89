/* SPDX-License-Identifier: MIT */
/* The USB drive's state from storaged (fw89/system/usb.h). The app about it runs while there is
 * something to show, and can't be closed until then. */
#include <errno.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/store.h>
#include <fw89/system/usb.h>
#include <storaged/storaged.h>

#include "sdk_port.h"
#include "ui/core.h"

#define APP       "usb"
#define ASK_MS    2000  /* without an event: one can get lost */
#define ASK_MS_LONG 10000

static_assert((int)FW89_USB_LISTING == STORAGED_USB_LISTING &&
              (int)FW89_USB_SAVING == STORAGED_USB_SAVING &&
              (int)FW89_USB_DISCONNECTED == STORAGED_USB_DISCONNECTED, "the same phases");

static struct storaged_usb_status usb;
static uint32_t heard_ms;
static bool show; /* the app has to come to the front */

static bool working(uint8_t phase) {
	return phase != STORAGED_USB_OFF && phase != STORAGED_USB_DISCONNECTED;
}

static bool store_busy(void) {
	char name[48];
	unsigned percent;
	const char *step;
	return fw89_store_job_get(name, sizeof(name), &percent, &step) == 1;
}

static void take(const struct bus_msg *m) {
	struct storaged_usb_status old = usb;
	memcpy(&usb, m->data, sizeof(usb));
	heard_ms = ui_ms();
	if (usb.failures != old.failures)
		fw89_error_show(ui_tr("usb.failed"));
	else if (usb.twice != old.twice)
		ui_notice_show(ui_tr("usb.twice_title"), ui_tr("usb.twice"));
	if (usb.busy != old.busy)
		ui_notice_show(ui_tr("usb.busy_title"), ui_tr("usb.busy"));
	bool began = (usb.phase == STORAGED_USB_LISTING && old.phase != usb.phase) ||
	        (old.phase == STORAGED_USB_OFF &&
	                (usb.phase == STORAGED_USB_ADB || usb.phase == STORAGED_USB_DISCONNECTED));
	/* A save of nothing but the PC's own bookkeeping is over at once. */
	bool saves = usb.phase == STORAGED_USB_SAVING && usb.writes && !(old.phase == usb.phase && old.writes);
	show = (show || began || saves) && usb.phase != STORAGED_USB_OFF;
	if (usb.phase == old.phase)
		return;
	ui_status.usb = working(usb.phase);
	fw89_app *app = ui_app_running(APP);
	if (app)
		ui_app_pin(app, usb.phase != STORAGED_USB_OFF);
	if (usb.phase == STORAGED_USB_OFF) {
		if (app)
			ui_app_end(app);
		if (old.phase == STORAGED_USB_SAVING && old.writes && usb.failures == old.failures && !ui_error_shown())
			ui_toast_show(ui_tr("usb.saved"), FW89_ICON_CHECK_CIRCLE);
	}
	ui_status_changed();
}

void ui_usb_in(const struct bus_msg *m) {
	take(m);
	ui_usb_tick();
}

uint32_t ui_usb_tick(void) {
	if (UI_SHELL_ONLY)
		return UI_TICK_NONE;
	/* The progress of a change to the apps stays in front. */
	if (show && !store_busy()) {
		show = false;
		if (fw89_app_start(APP, NULL) == 0)
			ui_app_pin(ui_app_running(APP), usb.phase != STORAGED_USB_OFF);
	}
	if (usb.phase == STORAGED_USB_OFF || !sdk_port_bus())
		return UI_TICK_NONE;
	uint32_t wait = working(usb.phase) && !ui_power.dark ? ASK_MS : ASK_MS_LONG;
	if (ui_ms() - heard_ms >= wait) {
		struct bus_msg reply;
		heard_ms = ui_ms();
		if (bus_call(sdk_port_bus(), BUS_EP_STORAGED, STORAGED_REQ_USB, NULL, 0, &reply, 200) >=
		                (int)sizeof(usb) && reply.h.status == 0)
			take(&reply);
	}
	return ui_tick_min(wait - (ui_ms() - heard_ms), show ? 1000u : UI_TICK_NONE);
}

void fw89_usb_get(struct fw89_usb *out) {
	*out = (struct fw89_usb){.has_adb = usb.has_adb, .adb = usb.adb, .disks = usb.disks,
	        .phase = usb.phase, .percent = usb.percent, .files = usb.files,
	        .read = usb.read_kib * 1024ull, .written = usb.written_kib * 1024ull,
	        .unsaved = usb.unsaved_kib * 1024ull};
}

static int ask(uint8_t action) {
	struct bus_msg reply;
	if (!sdk_port_bus())
		return -ENODEV;
	int ret = bus_call(sdk_port_bus(), BUS_EP_STORAGED, STORAGED_REQ_USB_ACTION, &action, 1, &reply, 1000);
	return ret < 0 ? ret : reply.h.status;
}

int fw89_usb_adb(bool on) {
	return ask(on ? STORAGED_USB_ADB_ON : STORAGED_USB_ADB_OFF);
}

int fw89_usb_share(void) {
	return ask(STORAGED_USB_DISKS_ON);
}

int fw89_usb_disconnect(void) {
	return ask(STORAGED_USB_DISCONNECT);
}

int fw89_usb_sync(void) {
	return ask(STORAGED_USB_SYNC);
}
