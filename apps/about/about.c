/* SPDX-License-Identifier: MIT */
/*
 * About (doc/ui/README.md, "Settings"): FW89's version, the phone, the build, free space,
 * and the battery. Settings opens it and supplies the strings.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/card.h>
#include <fw89/system/fs.h>
#include <fw89/system/device.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>

#include "battery.h"

static const char *subst(char *buf, size_t len, const char *key, const char *v) {
	const char *t = fw89_tr(key), *at = strstr(t, "{v}");
	if (!at)
		snprintf(buf, len, "%s", t);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, v, at + 3);
	return buf;
}

/* "12.5 MB free", or why there is no card. */
static const char *free_text(char *buf, size_t len, const char *dir) {
	uint64_t bytes, total, scale = 1;
	bool card = !strcmp(dir, FW89_FOLDER_CARD);
	const char *missing = card ? fw89_card_missing(false, NULL) : NULL;
	if (missing || !fw89_fs_space(dir, &bytes, &total, NULL)) {
		snprintf(buf, len, "%s",
		        missing ? missing : fw89_tr(card ? "settings.no_card" : "settings.unknown"));
		return buf;
	}
	unsigned unit = 0;
	while (unit < 3 && bytes >= scale * 1024) {
		scale *= 1024;
		unit++;
	}
	char ukey[32], size[24];
	snprintf(ukey, sizeof(ukey), "settings.units.%u", unit);
	uint64_t tenths = (bytes * 10 + scale / 2) / scale;
	if (unit == 0 || tenths >= 1000)
		snprintf(size, sizeof(size), "%llu %s", (unsigned long long)((tenths + 5) / 10),
		        fw89_tr(ukey));
	else
		snprintf(size, sizeof(size), "%llu%s%llu %s", (unsigned long long)(tenths / 10),
		        fw89_tr("settings.decimal"), (unsigned long long)(tenths % 10), fw89_tr(ukey));
	return subst(buf, len, "settings.free", size);
}

/* --- About ---------------------------------------------------------------------------------- */

enum {
	A_HERO,
	A_DEVICE,
	A_IMEI,
	A_HWID,
	A_BUILT,
	A_NUMBER,
	A_PHONE,
	A_CARD,
	A_BATTERY,
	A_COUNT
};

static const char *const labels[A_COUNT] = {
        [A_DEVICE] = "settings.device",
        [A_IMEI] = "settings.imei",
        [A_HWID] = "settings.hardware_id",
        [A_BUILT] = "settings.built",
        [A_NUMBER] = "settings.phone_number",
        [A_PHONE] = "settings.phone_memory",
        [A_CARD] = "settings.card",
        [A_BATTERY] = "settings.battery",
};

/* Without a card slot, the rows after the card's move up. */
static unsigned item(unsigned row) {
	return row >= A_CARD && !fw89_device_has_card_slot() ? row + 1 : row;
}

static void about_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	(void)s;
	unsigned i = item(row);
	static char sub[A_COUNT][40];
	char *b = sub[i];
	size_t n = sizeof(sub[i]);
	struct fw89_status st;
	char imei[16], from[12];
	const char *built = fw89_build_date();
	r->kind = FW89_ROW_DOUBLE;
	r->second_line_large = true;
	r->label = labels[i] ? fw89_tr(labels[i]) : NULL;
	r->second_line = b;
	switch (i) {
		case A_HERO:
			r->kind = FW89_ROW_MENU;
			r->second_line_large = false;
			r->icon = FW89_ICON_EQUALIZER | FW89_ICON_FILL;
			r->label = "FW89";
			snprintf(b, n, "%s", fw89_build_version());
			break;
		case A_DEVICE:
			snprintf(b, n, "%s · %s", fw89_device_model(), fw89_device_chip());
			break;
		case A_IMEI:
			fw89_device_get_imei(imei, sizeof(imei));
			if (!imei[0])
				snprintf(b, n, "%s", fw89_tr("settings.unknown"));
			else if (fw89_device_get_imei_source(from, sizeof(from)), !strncmp(from, "eeprom", 6))
				snprintf(b, n, "%s (%s)", imei, from);
			else
				snprintf(b, n, "%s", imei);
			break;
		case A_HWID:
			snprintf(b, n, "%u", fw89_device_hardware_id());
			break;
		case A_BUILT:
			/* "2026-12-06" as the phone writes dates: "06.12.2026". */
			snprintf(b, n, "%.2s.%.2s.%.4s · %s", built + 8, built + 5, built, fw89_build_commit());
			break;
		case A_NUMBER:
			fw89_status_get(&st);
			snprintf(b, n, "%s", st.msisdn[0] ? st.msisdn : fw89_tr("settings.unknown"));
			break;
		case A_PHONE:
			free_text(b, n, FW89_FOLDER_PHONE);
			break;
		case A_CARD:
			free_text(b, n, FW89_FOLDER_CARD);
			break;
		case A_BATTERY:
			r->tail = FW89_ROW_TAIL_ARROW;
			fw89_status_get(&st);
			if (st.battery_mv)
				snprintf(b, n, "%u%s%02u %s · %u %%", st.battery_mv / 1000,
				        fw89_tr("settings.decimal"), st.battery_mv % 1000 / 10,
				        fw89_tr("settings.volts"), st.battery);
			else if (st.battery == FW89_BATTERY_UNKNOWN)
				snprintf(b, n, "%s", fw89_tr("settings.unknown"));
			else
				snprintf(b, n, "%u %%", st.battery);
			break;
	}
}

static void about_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.about"));
	fw89_screen_set_list(s, fw89_device_has_card_slot() ? A_COUNT : A_COUNT - 1, FW89_ROW_MIXED, about_row, A_DEVICE);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void about_activate(fw89_screen *s, unsigned row) {
	if (item(row) == A_BATTERY)
		battery_open(fw89_screen_app(s));
}

static const struct fw89_screen_definition about_def = {
        .id = "about", .build = about_build, .row_chosen = about_activate};

static void card_changed(const struct fw89_event *ev, void *ctx) {
	(void)ev;
	fw89_list_refresh_visible_rows(ctx);
}

static int about_create(fw89_app *app) {
	/* The app's first screen: there as long as the app. */
	fw89_screen *s = fw89_screen_push(app, &about_def, NULL);
	if (!s)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_CARD, card_changed, s);
	return 0;
}

static void about_open(fw89_app *app, const char *arg) {
	if (!strcmp(arg, "battery"))
		battery_open(app);
	else if (!strcmp(arg, "statistics"))
		battery_statistics_open(app);
}

const struct fw89_app_definition fw89_app_about = {
        .id = "about",
        .name = "settings.about",
        .status_line = "settings.about_status",
        .icon = FW89_ICON_INFO,
        .create = about_create,
        .open = about_open,
        .hidden_in_menu = true,
};
