/* SPDX-License-Identifier: MIT */
/*
 * The USB drive while a PC uses it (doc/ui/README.md, "USB drive"): the listing's and the save's
 * progress, the transfer's numbers and the USB switches. ui/sdk/usb.c starts it, keeps it from
 * being closed and ends it with the connection.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/usb.h>

#define UPDATE_MS 250u

enum {
	ROW_DISKS,
	ROW_ADB,
	ROW_SYNC,
	ROW_SECTION,
	ROW_READ,
	ROW_WRITTEN,
	ROW_UNSAVED,
	ROW_COUNT,
};

static struct fw89_usb usb;
static fw89_screen *screen;
static fw89_timer *timer;
static fw89_el bar, detail;

static void detail_text(char *buf, size_t len) {
	if (usb.phase == FW89_USB_LISTING)
		fw89_trn("usb.files_n", usb.files, buf, len);
	else if (usb.phase == FW89_USB_SAVING)
		snprintf(buf, len, "%u%%", usb.percent);
	else
		buf[0] = 0;
}

static void progress(fw89_screen *s, const char *text, const char *hint) {
	char buf[32];
	bool shows_bar = usb.phase == FW89_USB_LISTING || usb.phase == FW89_USB_SAVING;
	bool square = fw89_ui_square();
	fw89_panel(s, FW89_GAP_M);
	fw89_el box = fw89_el_box(s, FW89_EL_ROOT, FW89_EL_FILL | FW89_EL_GROW | FW89_EL_CENTER,
	        square ? FW89_GAP_XS : FW89_GAP_M);
	fw89_el_icon(s, box, 0, FW89_ICON_USB | FW89_ICON_FILL,
	        square ? FW89_ICONSIZE_MENU : FW89_ICONSIZE_HERO, FW89_C_ACCENT);
	fw89_el_text(s, box, FW89_EL_WRAP | FW89_EL_CENTER, FW89_TEXT_BODY_STRONG, FW89_C_TEXT, fw89_tr(text));
	bar = fw89_el_bar(s, box, FW89_EL_FILL | (shows_bar ? 0 : FW89_EL_HIDDEN), 0, usb.percent, 100);
	detail_text(buf, sizeof(buf));
	detail = fw89_el_text(s, box, FW89_EL_CENTER, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	if (hint)
		fw89_el_text(s, box, FW89_EL_WRAP | FW89_EL_CENTER, FW89_TEXT_CAPTION, FW89_C_TEXT2, fw89_tr(hint));
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char value[24];
	(void)s;
	if (!usb.has_adb && i >= ROW_ADB)
		i++;
	r->kind = i == ROW_SECTION ? FW89_ROW_SECTION : FW89_ROW_SINGLE;
	switch (i) {
		case ROW_DISKS:
		case ROW_ADB:
			r->label = fw89_tr(i == ROW_ADB ? "usb.adb" : "usb.disks");
			r->tail = FW89_TAIL_TOGGLE;
			r->on = i == ROW_ADB ? usb.adb : usb.disks;
			return;
		case ROW_SYNC:
			r->label = fw89_tr("usb.sync");
			r->icon = FW89_ICON_ARROWS_CLOCKWISE;
			return;
		case ROW_SECTION:
			r->label = fw89_tr("usb.transferred");
			return;
		default:
			break;
	}
	r->label = fw89_tr(i == ROW_READ ? "usb.read" : i == ROW_WRITTEN ? "usb.written" : "usb.unsaved");
	r->tail = FW89_TAIL_VALUE;
	fw89_format_size(value, sizeof(value), i == ROW_READ ? usb.read : i == ROW_WRITTEN ? usb.written : usb.unsaved);
	r->value = value;
}

static void build(fw89_screen *s) {
	const char *left = NULL;
	uint16_t centre = FW89_ICON_NONE;
	fw89_title(s, fw89_tr("usb.name"));
	switch (usb.phase) {
		case FW89_USB_ADB:
		case FW89_USB_DISCONNECTED:
		case FW89_USB_CONNECTED:
			fw89_list(s, (usb.phase == FW89_USB_CONNECTED ? ROW_COUNT : ROW_SYNC) - !usb.has_adb,
			        -1, row, 0);
			centre = FW89_ICON_CHECK;
			break;
		case FW89_USB_LISTING:
			progress(s, "usb.listing", NULL);
			left = "usb.stop";
			centre = FW89_ICON_X;
			break;
		case FW89_USB_RECONNECTING:
			progress(s, "usb.reconnecting", NULL);
			if (usb.disks)
				left = "ui.cancel";
			break;
		case FW89_USB_FINISHING:
			progress(s, "usb.finishing", NULL);
			break;
		case FW89_USB_SAVING:
			progress(s, "usb.saving", "usb.battery");
			break;
		default:
			fw89_empty(s, FW89_ICON_USB, fw89_tr("usb.off"), NULL);
			break;
	}
	bool closes = usb.phase == FW89_USB_OFF;
	fw89_softkeys(s, left ? fw89_tr(left) : NULL, centre, fw89_tr(closes ? "ui.back" : "usb.hide"));
}

static void update(void *ctx) {
	struct fw89_usb old = usb;
	(void)ctx;
	fw89_usb_get(&usb);
	if (usb.phase != old.phase) {
		fw89_screen_rebuild(screen);
	} else if (memcmp(&old, &usb, sizeof(usb)) == 0) {
		return;
	} else if (usb.phase == FW89_USB_CONNECTED || usb.phase == FW89_USB_ADB ||
	        usb.phase == FW89_USB_DISCONNECTED) {
		fw89_list_refresh(screen);
	} else if (usb.phase == FW89_USB_LISTING || usb.phase == FW89_USB_SAVING) {
		char buf[32];
		detail_text(buf, sizeof(buf));
		fw89_el_set_text(screen, detail, buf);
		fw89_el_set_value(screen, bar, usb.percent);
	}
}

static void disconnect(void) {
	/* Refused when it is over already, which the next update shows. */
	(void)fw89_usb_disconnect();
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (usb.phase == FW89_USB_LISTING && k->role == FW89_ROLE_CENTER) {
		disconnect();
		return true;
	}
	if (k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	if (usb.phase == FW89_USB_LISTING || usb.phase == FW89_USB_RECONNECTING)
		disconnect();
	return true;
}

static void activate(fw89_screen *s, unsigned i) {
	(void)s;
	if (!usb.has_adb && i >= ROW_ADB)
		i++;
	if (i == ROW_DISKS) {
		if (usb.disks)
			disconnect();
		else
			(void)fw89_usb_share();
	} else if (i == ROW_ADB)
		(void)fw89_usb_adb(!usb.adb);
	else if (i == ROW_SYNC)
		(void)fw89_usb_sync();
}

static const char *where(fw89_screen *s) {
	static const char *const keys[] = {"usb.off", "usb.listing", "usb.connected", "usb.finishing",
	        "usb.saving", "usb.reconnecting", "usb.off", "usb.adb"};
	(void)s;
	return fw89_tr(keys[usb.phase]);
}

static const struct fw89_screen_def def = {
        .id = "usb", .build = build, .key = key, .activate = activate, .where = where};

static void resumed(fw89_app *app) {
	if (!timer)
		timer = fw89_timer_start(app, UPDATE_MS, true, update, NULL);
	update(NULL);
}

static void paused(fw89_app *app) {
	(void)app;
	fw89_timer_stop(timer);
	timer = NULL;
}

static int create(fw89_app *app) {
	fw89_usb_get(&usb);
	screen = fw89_screen_push(app, &def, NULL);
	if (!screen)
		return -ENOMEM;
	resumed(app);
	return 0;
}

const struct fw89_app_def fw89_app_usb = {
        .id = "usb",
        .name = "usb.name",
        .icon = FW89_ICON_USB,
        .create = create,
        .resume = resumed,
        .pause = paused,
        .destroy = paused,
        .menu_hidden = true,
};
