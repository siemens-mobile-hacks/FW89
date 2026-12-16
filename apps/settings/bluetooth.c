/* SPDX-License-Identifier: MIT */
/* Controller discovery and Bluetooth internet access via a nearby phone. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>

#include "settings.h"

struct bt_screen {
	struct fw89_bluetooth_status status;
	fw89_timer *poll;
	bool searched, ssh;
	fw89_screen *screen;
	char peer[18];
	char pin[17];
	unsigned used;
};

/* Use a numeric keypad panel so neither the editor nor the app switcher stores the PIN. */
static void clear_pin(struct bt_screen *bt) {
	volatile char *p = bt->pin;
	for (size_t i = 0; i < sizeof(bt->pin); i++)
		p[i] = 0;
	bt->used = 0;
}

static void pin_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr(bt->ssh ? "settings.ssh" : "settings.bt_pin"));
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	fw89_el_text(s, root, FW89_EL_CENTER | FW89_EL_DATA, FW89_TEXT_BODY, FW89_C_TEXT, bt->peer);
	fw89_el_text(s, root, FW89_EL_WRAP, FW89_TEXT_BODY, FW89_C_TEXT2, fw89_tr(bt->ssh ? "settings.ssh_info" : "settings.bt_android"));
	fw89_el_text(s, root, FW89_EL_WRAP, FW89_TEXT_BODY, FW89_C_TEXT, fw89_tr(bt->ssh ? "settings.ssh_code" : "settings.bt_code"));
	const char *mask = "****************";
	fw89_el_text(s, root, FW89_EL_CENTER, FW89_TEXT_BODY, FW89_C_TEXT,
	        bt->used ? mask + 16 - bt->used : fw89_tr("settings.bt_digits"));
	fw89_softkeys(s, bt->used ? fw89_tr(bt->ssh ? "ui.ok" : "settings.bt_connect") : NULL,
	        bt->used ? FW89_ICON_CHECK : FW89_ICON_NONE,
	        fw89_tr(bt->used ? "ui.clear" : "ui.cancel"));
}

static bool pin_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type != FW89_KEY_PRESS)
		return false;
	struct bt_screen *bt = fw89_screen_ctx(s);
	int digit = fw89_key_digit(key);
	if (digit >= 0) {
		if (bt->used < sizeof(bt->pin) - 1)
			bt->pin[bt->used++] = (char)('0' + digit);
	} else if (key->role == FW89_ROLE_SOFT_RIGHT && bt->used) {
		bt->pin[--bt->used] = 0;
	} else if (key->role == FW89_ROLE_CENTER || key->role == FW89_ROLE_SOFT_LEFT) {
		if (!bt->used)
			return true;
		int ret = bt->ssh ? fw89_bluetooth_ssh(bt->pin)
		                  : fw89_bluetooth_connect(bt->peer, bt->pin);
		if (ret < 0) {
			fw89_toast(fw89_tr("settings.bt_failed"), FW89_ICON_WARNING);
			return true;
		}
		fw89_screen_pop(s);
		fw89_list_set_focus(bt->screen, bt->ssh ? 4 : 1);
		return true;
	} else {
		return false;
	}
	fw89_screen_rebuild(s);
	return true;
}

static void pin_destroy(fw89_screen *s) {
	clear_pin(fw89_screen_ctx(s));
}

static const struct fw89_screen_def pin_def = {
        .id = "bt-pin", .build = pin_build, .key = pin_key, .destroy = pin_destroy};

static void pin_open(struct bt_screen *bt, const char *peer) {
	bt->ssh = false;
	snprintf(bt->peer, sizeof(bt->peer), "%s", peer);
	fw89_screen_push(fw89_screen_app(bt->screen), &pin_def, bt);
}

static bool active(const struct fw89_bluetooth_status *st) {
	return st->state == FW89_BT_READY && st->link != FW89_BT_DISCONNECTED &&
	       st->link != FW89_BT_LINK_ERROR;
}

static const char *link_text(const struct fw89_bluetooth_status *st) {
	switch (st->link) {
		case FW89_BT_CONNECTING:
			return fw89_tr("settings.bt_connecting");
		case FW89_BT_PAIRING:
			return fw89_tr("settings.bt_pairing");
		case FW89_BT_CONFIGURING:
			return fw89_tr("settings.bt_configuring");
		case FW89_BT_CONNECTED:
			return fw89_tr("settings.bt_connected");
		case FW89_BT_DISCONNECTING:
			return fw89_tr("settings.bt_disconnecting");
		default:
			return fw89_tr(st->link_error == -EACCES ? "settings.bt_rejected"
			                                        : "settings.bt_link_failed");
	}
}

static const char *bt_state(enum fw89_bt_state state) {
	switch (state) {
		case FW89_BT_OFF:
			return fw89_tr("settings.bt_off");
		case FW89_BT_STARTING:
			return fw89_tr("settings.bt_starting");
		case FW89_BT_READY:
			return fw89_tr("settings.bt_on");
		case FW89_BT_SCANNING:
			return fw89_tr("settings.bt_scanning");
		case FW89_BT_STOPPING:
			return fw89_tr("settings.bt_stopping");
		default:
			return fw89_tr("settings.bt_error");
	}
}

const char *bt_summary(const struct fw89_bluetooth_status *st) {
	return active(st) ? link_text(st) : bt_state(st->state);
}

static bool bt_busy(enum fw89_bt_state state) {
	return state == FW89_BT_STARTING || state == FW89_BT_STOPPING || state == FW89_BT_SCANNING;
}

static void bt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct bt_screen *bt = fw89_screen_ctx(s);
	const struct fw89_bluetooth_status *st = &bt->status;
	if (i == 0) {
		r->label = fw89_tr("settings.bluetooth");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = st->state == FW89_BT_READY || st->state == FW89_BT_SCANNING;
		r->sub = bt_state(st->state == FW89_BT_SCANNING ? FW89_BT_READY : st->state);
		if (st->state == FW89_BT_STARTING || st->state == FW89_BT_STOPPING)
			r->flags = FW89_ROW_DIM;
	} else if (i == 1 && (active(st) || st->link == FW89_BT_LINK_ERROR)) {
		r->label = link_text(st);
		if (st->link == FW89_BT_LINK_ERROR)
			r->sub = fw89_tr("settings.bt_retry");
		else if (st->link == FW89_BT_DISCONNECTING)
			r->flags = FW89_ROW_DIM;
		else
			r->sub = fw89_tr(st->link == FW89_BT_CONNECTED ? "settings.bt_disconnect"
			                                                : "ui.cancel");
	} else if (i == 4 && st->link == FW89_BT_CONNECTED) {
		r->label = fw89_tr("settings.ssh");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = st->ssh;
		r->sub = fw89_tr(st->ssh ? "settings.ssh_running" : "settings.ssh_code");
	} else if (active(st)) {
		r->label = fw89_tr(i == 2 ? "settings.bt_peer" : "settings.bt_ip");
		r->sub = i == 2 ? st->peer : st->ip;
		r->flags = FW89_ROW_DATA2;
	} else if (i == 1 || (i == 2 && st->link == FW89_BT_LINK_ERROR)) {
		r->label = fw89_tr("settings.bt_search");
		if (st->state == FW89_BT_SCANNING) {
			r->sub = bt_state(st->state);
			r->flags = FW89_ROW_DIM;
		} else if (st->error) {
			r->sub = fw89_tr("settings.bt_failed");
		} else if (bt->searched && !st->count) {
			r->sub = fw89_tr("settings.bt_empty");
		} else {
			r->sub = fw89_tr(st->count ? "settings.bt_select" : "settings.bt_nearby");
		}
	} else if (i == 2) {
		r->label = fw89_tr("settings.bt_address");
		r->sub = st->address;
		r->flags = FW89_ROW_DATA2;
	} else {
		const struct fw89_bt_device *d = &st->devices[i - 3];
		r->icon = FW89_ICON_DEVICE_MOBILE;
		r->tail = FW89_TAIL_NEXT;
		r->label = d->name[0] ? d->name : fw89_tr("settings.unknown");
		r->sub = d->address;
		r->flags = FW89_ROW_DATA | FW89_ROW_DATA2;
	}
}

static void bt_poll(void *ctx);

static void bt_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_bluetooth_status(&bt->status);
	enum fw89_bt_state state = bt->status.state;
	if (state == FW89_BT_SCANNING)
		bt->searched = true;
	if (bt_busy(state) || active(&bt->status)) {
		if (!bt->poll)
			bt->poll = fw89_timer_start(fw89_screen_app(s), 400, true, bt_poll, s);
	} else {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	bool on = state == FW89_BT_READY || state == FW89_BT_SCANNING;
	fw89_title(s, fw89_tr("settings.bluetooth"));
	unsigned count = active(&bt->status) ? 3u + (bt->status.ip[0] != 0) + (bt->status.link == FW89_BT_CONNECTED) : 3u + bt->status.count;
	fw89_list(s, on ? count : 1, FW89_ROW_DOUBLE, bt_row, 0);
	fw89_softkeys(s, NULL, state == FW89_BT_STARTING || state == FW89_BT_STOPPING
	                              ? FW89_ICON_NONE : FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void bt_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct bt_screen *bt = fw89_screen_ctx(s);
	struct fw89_bluetooth_status next = {0};
	fw89_bluetooth_status(&next);
	if (!bt_busy(next.state) && !active(&next)) {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	if (memcmp(&bt->status, &next, sizeof(next)))
		fw89_screen_rebuild(s);
}

static void bt_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	enum fw89_bt_state state = bt->status.state;
	if (bt_busy(state) && !(row == 0 && state == FW89_BT_SCANNING)) {
		if (!bt->poll)
			fw89_screen_rebuild(s);
		return;
	}
	int ret;
	if (row == 0) {
		ret = fw89_bluetooth_enable(state == FW89_BT_OFF || state == FW89_BT_ERROR);
		if (!ret)
			bt->searched = false;
	} else if (state == FW89_BT_READY &&
	           (row == 1 || (row == 2 && bt->status.link == FW89_BT_LINK_ERROR))) {
		if (row == 1 && bt->status.link == FW89_BT_LINK_ERROR && bt->status.peer[0]) {
			pin_open(bt, bt->status.peer);
			return;
		}
		if (active(&bt->status)) {
			if (bt->status.link != FW89_BT_DISCONNECTING && fw89_bluetooth_disconnect() < 0)
				fw89_toast(fw89_tr("settings.bt_failed"), FW89_ICON_WARNING);
			fw89_screen_rebuild(s);
			return;
		}
		ret = fw89_bluetooth_discover();
		if (!ret)
			bt->searched = true;
	} else if (row == 4 && bt->status.link == FW89_BT_CONNECTED) {
		if (!bt->status.ssh) {
			bt->ssh = true;
			snprintf(bt->peer, sizeof(bt->peer), "%s", bt->status.ip);
			fw89_screen_push(fw89_screen_app(s), &pin_def, bt);
			return;
		}
		ret = fw89_bluetooth_ssh(NULL);
	} else if (state == FW89_BT_READY && !active(&bt->status) && row >= 3 &&
	           row - 3 < bt->status.count) {
		pin_open(bt, bt->status.devices[row - 3].address);
		return;
	} else {
		return;
	}
	if (ret < 0)
		fw89_toast(fw89_tr("settings.bt_failed"), FW89_ICON_WARNING);
	fw89_screen_rebuild(s);
}

static void bt_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_timer_stop(bt->poll);
	fw89_app_set_data(fw89_screen_app(s), NULL);
	free(bt);
}

static const struct fw89_screen_def bt_def = {
        .id = "bluetooth", .build = bt_build, .activate = bt_activate, .destroy = bt_destroy};

void bt_push(fw89_app *app) {
	struct bt_screen *bt = calloc(1, sizeof(*bt));
	if (!bt) {
		fw89_toast(fw89_tr("settings.bt_failed"), FW89_ICON_WARNING);
		return;
	}
	fw89_app_set_data(app, bt);
	bt->screen = fw89_screen_push(app, &bt_def, bt);
}

void bt_pause(fw89_app *app) {
	struct bt_screen *bt = fw89_app_data(app);
	if (bt) {
		clear_pin(bt);
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
}
