/* SPDX-License-Identifier: MIT */
/* Bluetooth discovery, pairing and single-peer services. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>

#include "settings.h"

struct bt_screen {
	struct fw89_bluetooth_status status;
	struct fw89_bluetooth_details details;
	bool paired, pairing;
	unsigned page, pending, replace;
	char codec[40];
	fw89_timer *poll;
	bool searched, keys_only, automatic, more, querying;
	unsigned last, history, reported;
	uint8_t actions[14];
	char name[64];
	fw89_screen *detail;
	char secret[20];
	unsigned mode, held;
	fw89_screen *child;
	fw89_screen *screen;
	char peer[18];
	char saved[64 * 18], saved_names[64][64];
	unsigned saved_count, count;
	struct fw89_bt_device devices[FW89_BT_DEVICES];
};

static bool active(const struct fw89_bluetooth_status *st);

static int preferences(struct bt_screen *bt, int change) {
	int rc = fw89_bluetooth_preferences(bt->peer, change, &bt->last, &bt->history,
	                                     &bt->reported, bt->name, sizeof(bt->name));
	if (rc >= 0)
		bt->automatic = rc;
	return rc;
}

static const char *const profiles[] = {
	"settings.bt_join_name", "settings.bt_read_name", "settings.bt_write_name", "settings.bt_local_name",
	"settings.bt_reverse_name", "settings.bt_pad", "settings.bt_audio_name", "settings.bt_headphones_name",
	"ui.bt_pair_only", "settings.bt_profiles", "files.send_bt"
};

static const char *profile(unsigned mode) {
	return fw89_tr(mode <= FW89_BT_PUSH ? profiles[mode] : "settings.bluetooth");
}

enum { AUTOMATIC, REFRESH, MORE, RENEW, FORGET, OPTIONS, STOP, PROFILE };
enum { SERVICES, PERMISSIONS, NETWORK, TETHER, PREFS };

static unsigned device_actions(struct bt_screen *bt) {
	static const unsigned order[] = {FW89_BT_BROWSE, FW89_BT_LOCAL, FW89_BT_JOIN, FW89_BT_GAMEPAD,
	                                 FW89_BT_AUDIO, FW89_BT_HEADPHONES};
	unsigned n = 0, known = (bt->history | bt->reported) & 255;
	if (bt->page == PERMISSIONS || bt->page == NETWORK) {
		bt->actions[n++] = PROFILE + (bt->page == PERMISSIONS ? FW89_BT_BROWSE : FW89_BT_LOCAL);
		bt->actions[n++] = PROFILE + (bt->page == PERMISSIONS ? FW89_BT_WRITE : FW89_BT_REVERSE);
		return n;
	}
	if (bt->page == PREFS) {
		bt->actions[n++] = AUTOMATIC;
		bt->actions[n++] = REFRESH;
		bt->actions[n++] = RENEW;
		bt->actions[n++] = FORGET;
		return n;
	}
	if (!bt->paired)
		bt->actions[n++] = PROFILE + FW89_BT_PAIR_ONLY;
	if (active(&bt->status) && !strcmp(bt->peer, bt->status.peer))
		bt->actions[n++] = STOP;
	if (known & (1u << FW89_BT_WRITE))
		known |= 1u << FW89_BT_BROWSE;
	if (known & (1u << FW89_BT_REVERSE))
		known |= 1u << FW89_BT_LOCAL;
	bool hidden = false;
	for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
		if (known && !(known & (1u << order[i]))) {
			hidden = true;
			if (!bt->more)
				continue;
		}
		bt->actions[n++] = PROFILE + order[i];
	}
	if (hidden)
		bt->actions[n++] = MORE;
	if (bt->paired)
		bt->actions[n++] = OPTIONS;
	return n;
}

static void device_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	unsigned id = bt->actions[row];
	r->tail = FW89_TAIL_NEXT;
	if (id == AUTOMATIC) {
		r->label = fw89_tr("settings.bt_auto");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = bt->automatic;
		bool manual = bt->last >= FW89_BT_BROWSE && bt->last <= FW89_BT_REVERSE;
		r->sub = fw89_tr(!bt->history || manual ? "settings.bt_auto_hint" :
		                 bt->last == FW89_BT_GAMEPAD || bt->last == FW89_BT_AUDIO ?
		                 "settings.bt_auto_host" : "settings.bt_auto_range");
	} else if (id == OPTIONS) {
		r->label = fw89_tr("settings.bt_device");
		r->sub = fw89_tr("settings.bt_auto_settings");
	} else if (id == MORE) {
		r->label = fw89_tr(bt->more ? "settings.bt_less" : "settings.bt_more");
		r->sub = fw89_tr("settings.bt_unconfirmed");
	} else if (id == STOP) {
		r->label = fw89_tr(bt->status.link == FW89_BT_CONNECTED ? "settings.bt_disconnect" : "ui.cancel");
		r->sub = profile(bt->details.mode);
	} else if (id == REFRESH) {
		r->label = fw89_tr(bt->querying ? "settings.bt_scanning" : "settings.bt_profiles");
		r->sub = fw89_tr("settings.bt_refresh");
	} else if (id == RENEW || id == FORGET) {
		r->label = fw89_tr(id == RENEW ? "settings.bt_renew" : "settings.bt_forget");
		r->sub = bt->peer;
	} else {
		static const char *const hints[] = {
			"settings.bt_join_hint", "settings.bt_share_hint", "settings.bt_access_write",
			"settings.bt_local_hint", "settings.bt_reverse_hint", "settings.bt_host_hint",
			"settings.bt_pc_hint", "settings.bt_phone_hint", "settings.bt_pair_hint"
		};
		unsigned mode = id - PROFILE;
		bool files = mode == FW89_BT_BROWSE;
		r->label = files && bt->page == SERVICES ? fw89_tr("settings.bt_share_files") : profile(mode);
		r->sub = fw89_tr(files && bt->page == PERMISSIONS ? "settings.bt_access_read" : hints[mode]);
	}
}

static void device_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_bluetooth_status(&bt->status);
	fw89_bluetooth_details(&bt->details);
	bt->paired = preferences(bt, -1) >= 0;
	const char *peer = bt->name[0] ? bt->name : bt->peer;
	if (bt->page == TETHER) {
		fw89_title(s, profile(FW89_BT_JOIN));
		fw89_el root = fw89_panel(s, FW89_GAP_S);
		fw89_el_text(s, root, FW89_EL_DATA, FW89_TEXT_BODY_STRONG, FW89_C_TEXT, peer);
		fw89_el_text(s, root, FW89_EL_WRAP, FW89_TEXT_BODY, FW89_C_TEXT, fw89_tr("settings.bt_join_help"));
		fw89_softkeys(s, fw89_tr("settings.bt_connect"), FW89_ICON_CHECK, fw89_tr("ui.back"));
		return;
	}
	fw89_title(s, bt->page == PERMISSIONS ? fw89_tr("settings.bt_share_files") :
	              bt->page == NETWORK ? profile(FW89_BT_LOCAL) :
	              bt->page == PREFS ? fw89_tr("settings.bt_device") : peer);
	fw89_list(s, device_actions(bt), FW89_ROW_DOUBLE, device_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void page(fw89_screen *s, unsigned id) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bt->page = id;
	fw89_screen_rebuild(s);
	if (id != TETHER)
		fw89_list_set_focus(s, 0);
}

static void change_service(fw89_screen *s, bool accept) {
	if (!accept)
		return;
	struct bt_screen *bt = fw89_screen_ctx(s);
	int rc = fw89_bluetooth_start(bt->peer, bt->pending, NULL, bt->replace);
	if (rc < 0) {
		fw89_toast(fw89_tr(rc == -ENOSPC ? "settings.bt_full" : "settings.bt_failed"), FW89_ICON_WARNING);
		return;
	}
	if (bt->pending == FW89_BT_PROFILES) {
		bt->querying = true;
		fw89_screen_rebuild(s);
		return;
	}
	bt->pairing = bt->pending == FW89_BT_PAIR_ONLY;
	fw89_screen_pop(s);
	fw89_screen_rebuild(bt->screen);
	fw89_list_set_focus(bt->screen, 1);
}

static void begin_service(fw89_screen *s, unsigned mode) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bt->pending = mode;
	fw89_bluetooth_details(&bt->details);
	bt->replace = bt->details.session;
	if (!bt->replace) {
		change_service(s, true);
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .title = fw89_tr("settings.bt_change"),
	        .name = profile(mode), .text = fw89_tr("settings.bt_end_link"),
	        .left = fw89_tr("settings.bt_switch_now"), .right = fw89_tr("ui.cancel"), .done = change_service};
	fw89_dialog_show(s, &d);
}

static bool device_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type != FW89_KEY_PRESS)
		return false;
	struct bt_screen *bt = fw89_screen_ctx(s);
	if (key->role == FW89_ROLE_SOFT_RIGHT && bt->page != SERVICES) {
		page(s, SERVICES);
		return true;
	}
	if (bt->page == TETHER && (key->role == FW89_ROLE_CENTER || key->role == FW89_ROLE_SOFT_LEFT)) {
		begin_service(s, FW89_BT_JOIN);
		return true;
	}
	return false;
}

static void device_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	unsigned id = bt->actions[row];
	if (id == OPTIONS || id == MORE) {
		if (id == OPTIONS)
			page(s, PREFS);
		else {
			bt->more = !bt->more;
			fw89_screen_rebuild(s);
		}
		return;
	}
	if (id >= PROFILE) {
		unsigned mode = id - PROFILE;
		if (bt->page == SERVICES && (mode == FW89_BT_BROWSE || mode == FW89_BT_LOCAL || !mode))
			page(s, !mode ? TETHER : mode == FW89_BT_BROWSE ? PERMISSIONS : NETWORK);
		else
			begin_service(s, mode);
		return;
	}
	if (id == REFRESH || id == RENEW) {
		if (!bt->querying)
			begin_service(s, id == REFRESH ? FW89_BT_PROFILES : FW89_BT_PAIR_ONLY);
		return;
	}
	int rc = id == AUTOMATIC ? preferences(bt, !bt->automatic) :
	         id == STOP ? fw89_bluetooth_disconnect() : fw89_bluetooth_bond(bt->peer, true);
	if (rc < 0)
		fw89_toast(fw89_tr(rc == -EBUSY ? "settings.bt_idle_hint" : "settings.bt_failed"), FW89_ICON_WARNING);
	else if (id == STOP || id == FORGET) {
		fw89_screen_pop(s);
		fw89_screen_rebuild(bt->screen);
		return;
	}
	fw89_screen_rebuild(s);
}

static void device_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bt->detail = NULL;
	bt->querying = bt->more = false;
}

static const struct fw89_screen_def device_def = {
	.id = "bt-device", .build = device_build, .key = device_key,
	.activate = device_activate, .destroy = device_destroy};

static void device_open(struct bt_screen *bt, const char *peer) {
	bt->page = SERVICES;
	bt->last = bt->history = bt->reported = 0;
	bt->name[0] = 0;
	snprintf(bt->peer, sizeof(bt->peer), "%s", peer);
	for (unsigned i = 0; i < bt->count; i++)
		if (!strcmp(bt->devices[i].address, peer))
			memcpy(bt->name, bt->devices[i].name, sizeof(bt->name));
	bt->detail = fw89_screen_push(fw89_screen_app(bt->screen), &device_def, bt);
}


static void hide_password(struct bt_screen *bt) {
	volatile char *p = bt->secret;
	for (unsigned i = 0; i < sizeof(bt->secret); i++)
		p[i] = 0;
}

static void pad_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.bt_pad"));
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	fw89_el_text(s, root, FW89_EL_WRAP, FW89_TEXT_BODY, FW89_C_TEXT, fw89_tr("settings.bt_pad_help"));
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool pad_key(fw89_screen *s, const struct fw89_key *key) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	int digit = fw89_key_digit(key);
	unsigned mask;
	switch (key->role) {
	case FW89_ROLE_LEFT: mask = 256; break;
	case FW89_ROLE_RIGHT: mask = 512; break;
	case FW89_ROLE_UP: mask = 1024; break;
	case FW89_ROLE_DOWN: mask = 2048; break;
	default:
		if (digit < 1 || digit > 8)
			return false;
		mask = 1u << (digit - 1);
	}
	if (key->type == FW89_KEY_PRESS)
		bt->held |= mask;
	else if (key->type == FW89_KEY_RELEASE)
		bt->held &= ~mask;
	else
		return true;
	int x = !!(bt->held & 512) - !!(bt->held & 256);
	int y = !!(bt->held & 2048) - !!(bt->held & 1024);
	fw89_bluetooth_gamepad(x, y, bt->held & 255);
	return true;
}

static void pad_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bt->held = 0;
	bt->child = NULL;
	fw89_bluetooth_gamepad(0, 0, 0);
}

static const struct fw89_screen_def pad_def = {
	.id = "bt-pad", .build = pad_build, .key = pad_key, .destroy = pad_destroy};

static void ssh_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	if (!row) {
		r->label = fw89_tr("settings.ssh");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = bt->status.ssh;
		r->sub = fw89_tr(bt->status.ssh ? "settings.ssh_running" : "settings.ssh_info");
	} else if (row == 1) {
		r->label = fw89_tr("settings.ssh_password");
		r->on = !bt->keys_only;
		r->tail = FW89_TAIL_TOGGLE;
		r->sub = fw89_tr(bt->keys_only ? "settings.ssh_keys" : "settings.ssh_both");
		if (bt->status.ssh)
			r->flags = FW89_ROW_DIM;
	} else if (row == 2) {
		r->label = fw89_tr(bt->secret[0] ? "settings.ssh_hide" : "settings.ssh_show");
		r->sub = bt->secret[0] ? bt->secret : NULL;
		r->flags = FW89_ROW_DATA2;
	} else {
		r->label = fw89_tr("settings.ssh_generate");
		if (bt->status.ssh)
			r->flags = FW89_ROW_DIM;
	}
}

static void ssh_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_bluetooth_status(&bt->status);
	bt->keys_only = fw89_bluetooth_ssh_control(FW89_SSH_KEYS_ONLY, NULL) == 1;
	fw89_title(s, fw89_tr("settings.ssh"));
	fw89_list(s, bt->keys_only ? 2 : 4, FW89_ROW_DOUBLE, ssh_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void ssh_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bool visible = bt->secret[0];
	hide_password(bt);
	int rc = 0;
	if (row == 0) {
		rc = fw89_bluetooth_ssh_control(bt->status.ssh ? FW89_SSH_STOP : FW89_SSH_START, NULL);
	} else if (row == 2) {
		if (!visible)
			rc = fw89_bluetooth_ssh_control(FW89_SSH_SHOW, bt->secret);
	} else if (bt->status.ssh) {
		fw89_toast(fw89_tr("settings.ssh_stop"), FW89_ICON_WARNING);
	} else if (row == 1) {
		rc = fw89_bluetooth_ssh_control(FW89_SSH_TOGGLE_PASSWORD, NULL);
	} else {
		rc = fw89_bluetooth_ssh_control(FW89_SSH_GENERATE, NULL);
		if (!rc)
			rc = fw89_bluetooth_ssh_control(FW89_SSH_SHOW, bt->secret);
	}
	if (rc < 0) {
		const char *msg = rc == -ENOENT && row == 2 ? "settings.ssh_empty" :
		                  bt->keys_only ? "settings.ssh_no_keys" : "settings.bt_failed";
		fw89_toast(fw89_tr(msg), FW89_ICON_WARNING);
	}
	fw89_screen_rebuild(s);
}

static void ssh_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	bt->child = NULL;
	hide_password(bt);
}

static const struct fw89_screen_def ssh_def = {
	.id = "bt-ssh", .build = ssh_build, .activate = ssh_activate, .destroy = ssh_destroy};

static bool active(const struct fw89_bluetooth_status *st) {
	return st->state == FW89_BT_READY && st->link != FW89_BT_DISCONNECTED &&
	       st->link != FW89_BT_LINK_ERROR;
}

static const char *link_text(const struct fw89_bluetooth_status *st) {
	switch (st->link) {
		case FW89_BT_LISTENING:
			return fw89_tr("settings.bt_listening");
		case FW89_BT_CONNECTING:
			return fw89_tr("settings.bt_connecting");
		case FW89_BT_PAIRING:
			return fw89_tr("settings.bt_pairing");
		case FW89_BT_CONFIGURING:
			return fw89_tr("settings.bt_configuring");
		case FW89_BT_CONNECTED:
			return fw89_tr(st->ip[0] ? "settings.bt_connected" : "settings.bt_link_up");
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

/* Keep the peer and both IP addresses on the S75's four visible rows.
 * The same order drives drawing and activation. */
static unsigned row_id(const struct bt_screen *bt, unsigned row) {
	if (bt->status.link == FW89_BT_CONNECTED && bt->status.ip[0]) {
		static const uint8_t network[] = {2, 1, 3, 4, 5, 0, 6};
		return network[row];
	}
	if (bt->saved_count && !bt->count && row && bt->status.link == FW89_BT_DISCONNECTED)
		return row <= bt->saved_count ? row + 2 : row - bt->saved_count;
	return row;
}

static void bt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct bt_screen *bt = fw89_screen_ctx(s);
	const struct fw89_bluetooth_status *st = &bt->status;
	i = row_id(bt, i);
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
	} else if (i == 2 && st->link == FW89_BT_CONNECTED && !st->ip[0] && bt->mode == FW89_BT_GAMEPAD) {
		r->label = fw89_tr("settings.bt_pad");
		r->tail = FW89_TAIL_NEXT;
		r->sub = bt->details.name[0] ? bt->details.name : st->peer;
	} else if (i == 5 && st->link == FW89_BT_CONNECTED && st->ip[0]) {
		r->label = fw89_tr("settings.ssh");
		r->tail = FW89_TAIL_TOGGLE;
		r->on = st->ssh;
		r->sub = fw89_tr(st->ssh ? "settings.ssh_running" : "settings.ssh_manage");
	} else if (active(st) && i == 2) {
		r->label = fw89_tr("settings.bt_peer");
		r->sub = bt->details.name[0] ? bt->details.name : st->peer;
		r->flags = FW89_ROW_DATA2;
		r->tail = FW89_TAIL_NEXT;
	} else if (active(st) && st->ip[0]) {
		bool router = i == 6 || (i == 4 && !bt->details.peer_ip[0] && bt->details.gateway[0]);
		r->label = fw89_tr(i == 3 ? "settings.bt_ip" : router ? "settings.bt_gateway" : "settings.bt_peer_ip");
		r->sub = i == 3 ? st->ip : router ? bt->details.gateway :
		         bt->details.peer_ip[0] ? bt->details.peer_ip : fw89_tr("settings.bt_unknown_ip");
		r->flags = FW89_ROW_DATA2;
	} else if (active(st)) {
		bool files = bt->mode == FW89_BT_BROWSE || bt->mode == FW89_BT_WRITE;
		r->label = fw89_tr(bt->details.rate ? "settings.bt_codec" : files ? "settings.bt_access" : "settings.bt_active");
		r->sub = bt->details.rate ? bt->codec : profile(bt->mode);
		r->tail = FW89_TAIL_NEXT;
	} else if (i == 1 || (i == 2 && st->link == FW89_BT_LINK_ERROR)) {
		r->label = fw89_tr("settings.bt_search");
		if (st->state == FW89_BT_SCANNING) {
			r->label = fw89_tr("settings.bt_stop_search");
			r->sub = bt_state(st->state);
		} else if (st->error) {
			r->sub = fw89_tr("settings.bt_failed");
		} else if (bt->searched && !bt->count) {
			r->sub = fw89_tr("settings.bt_empty");
		} else {
			r->sub = fw89_tr(bt->count ? "settings.bt_select" : "settings.bt_nearby");
		}
	} else if (i == 2) {
		r->label = fw89_tr("settings.bt_address");
		r->sub = st->address;
		r->flags = FW89_ROW_DATA2;
	} else if (i - 3 >= bt->count) {
		unsigned index = i - 3 - bt->count;
		r->label = bt->saved_names[index][0] ? bt->saved_names[index] : fw89_tr("settings.bt_paired");
		r->sub = bt->saved_names[index][0] ? fw89_tr("settings.bt_paired") : bt->saved + 18 * index;
		r->flags = FW89_ROW_DATA2;
		r->tail = FW89_TAIL_NEXT;
	} else {
		const struct fw89_bt_device *d = &bt->devices[i - 3];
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
	bt->count = fw89_bluetooth_devices(bt->devices, FW89_BT_DEVICES);
	fw89_bluetooth_details(&bt->details);
	bt->mode = bt->details.mode;
	if (bt->details.rate)
		snprintf(bt->codec, sizeof(bt->codec), "%s / %s kHz", bt->details.aac ? "AAC" : "SBC",
		         bt->details.rate == 44100 ? "44.1" : "48");
	enum fw89_bt_state state = bt->status.state;
	if (state == FW89_BT_SCANNING)
		bt->searched = true;
	if (bt_busy(state) || state == FW89_BT_READY) {
		if (!bt->poll)
			bt->poll = fw89_timer_start(fw89_screen_app(s), 400, true, bt_poll, s);
	} else {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	bool on = state == FW89_BT_READY || state == FW89_BT_SCANNING;
	bool sharing = bt->mode == FW89_BT_BROWSE || bt->mode == FW89_BT_WRITE;
	const char *title = sharing ? fw89_tr("settings.bt_share_files") : profile(bt->mode);
	fw89_title(s, bt->status.link == FW89_BT_CONNECTED ? title : fw89_tr("settings.bluetooth"));
	bt->saved_count = 0;
	if (!active(&bt->status) && state == FW89_BT_READY) {
		unsigned n = fw89_bluetooth_bonds(bt->saved, sizeof(bt->saved));
		for (unsigned i = 0; i < n; i++) {
			const char *peer = bt->saved + 18 * i;
			unsigned j = 0;
			while (j < bt->count && strcmp(peer, bt->devices[j].address))
				j++;
			if (j == bt->count) {
				char *name = bt->saved_names[bt->saved_count];
				name[0] = 0;
				fw89_bluetooth_preferences(peer, -1, NULL, NULL, NULL, name, sizeof(bt->saved_names[0]));
				memmove(bt->saved + 18 * bt->saved_count++, peer, 18);
			}
		}
	}
	if (bt->status.link == FW89_BT_LISTENING && state == FW89_BT_READY) {
		const char *hint = sharing ? "settings.bt_wait_files" :
		                   bt->mode == FW89_BT_LOCAL ? "settings.bt_wait_net" :
		                   bt->mode == FW89_BT_REVERSE ? "settings.bt_wait_reverse" :
		                   bt->mode == FW89_BT_GAMEPAD ? "settings.bt_wait_pad" : "settings.bt_wait_audio";
		fw89_title(s, title);
		fw89_el root = fw89_panel(s, FW89_GAP_S);
		fw89_el_text(s, root, FW89_EL_DATA, FW89_TEXT_BODY_STRONG, FW89_C_TEXT,
		             bt->details.name[0] ? bt->details.name : bt->status.peer);
		fw89_el_text(s, root, FW89_EL_WRAP, FW89_TEXT_BODY, FW89_C_TEXT, fw89_tr(hint));
		char timer[48];
		snprintf(timer, sizeof(timer), "%s %u:%02u", fw89_tr("settings.bt_waiting"),
		         bt->details.seconds / 60, bt->details.seconds % 60);
		fw89_el_text(s, root, 0, FW89_TEXT_CAPTION, FW89_C_ACCENT, timer);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.cancel"));
		return;
	}
	unsigned count = 3u + bt->count + bt->saved_count;
	if (active(&bt->status)) {
		count = 4;
		if (bt->status.ip[0])
			count = 6 + (bt->details.peer_ip[0] && bt->details.gateway[0] &&
			             strcmp(bt->details.peer_ip, bt->details.gateway));
	}
	fw89_list(s, on ? count : 1, FW89_ROW_DOUBLE, bt_row, 0);
	const char *left = bt->status.link == FW89_BT_CONNECTED ? fw89_tr("settings.bt_services") :
	                   bt->saved_count && !bt->count && bt->status.link == FW89_BT_DISCONNECTED ?
	                   fw89_tr("settings.bt_add") : NULL;
	fw89_softkeys(s, left, state == FW89_BT_STARTING || state == FW89_BT_STOPPING
	                       ? FW89_ICON_NONE : FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void bt_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct bt_screen *bt = fw89_screen_ctx(s);
	struct fw89_bluetooth_status next = {0};
	struct fw89_bluetooth_details details;
	fw89_bluetooth_status(&next);
	fw89_bluetooth_details(&details);
	if (bt->pairing && !active(&next)) {
		bt->pairing = false;
		if (next.link == FW89_BT_DISCONNECTED && fw89_bluetooth_bond(bt->peer, false) == 1)
			fw89_toast(fw89_tr("settings.bt_paired_now"), FW89_ICON_CHECK);
	}
	if (!bt_busy(next.state) && next.state != FW89_BT_READY) {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	if (next.link != FW89_BT_CONNECTED && bt->child)
		fw89_screen_pop(bt->child);
	if (bt->querying && !active(&next)) {
		bt->querying = false;
		if (next.link == FW89_BT_LINK_ERROR)
			fw89_toast(fw89_tr(next.link_error == -EACCES ? "settings.bt_rejected" :
			                   "settings.bt_no_profiles"), FW89_ICON_WARNING);
		page(bt->detail, SERVICES);
	} else if (memcmp(&bt->status, &next, sizeof(next)) ||
	           memcmp(&bt->details, &details, sizeof(details))) {
		fw89_screen_rebuild(bt->detail ? bt->detail : s);
	}
}

static void bt_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	enum fw89_bt_state state = bt->status.state;
	row = row_id(bt, row);
	if (state == FW89_BT_SCANNING && row == 1) {
		fw89_bluetooth_stop_search();
		return;
	}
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
			device_open(bt, bt->status.peer);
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
	} else if (row == 2 && bt->status.link == FW89_BT_CONNECTED && !bt->status.ip[0] &&
	           bt->mode == FW89_BT_GAMEPAD) {
		bt->child = fw89_screen_push(fw89_screen_app(s), &pad_def, bt);
		return;
	} else if (row == 5 && bt->status.ip[0] && bt->status.link == FW89_BT_CONNECTED) {
		bt->child = fw89_screen_push(fw89_screen_app(s), &ssh_def, bt);
		return;
	} else if (bt->status.link == FW89_BT_CONNECTED && (row == 2 || (row == 3 && !bt->status.ip[0]))) {
		device_open(bt, bt->status.peer);
		return;
	} else if (state == FW89_BT_READY && !active(&bt->status) && row >= 3 &&
	           row - 3 < bt->count + bt->saved_count) {
		unsigned i = row - 3;
		device_open(bt, i < bt->count ? bt->devices[i].address :
		                                  bt->saved + 18 * (i - bt->count));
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

static bool bt_key(fw89_screen *s, const struct fw89_key *key) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	if (key->type != FW89_KEY_PRESS)
		return false;
	if (key->role == FW89_ROLE_SOFT_LEFT) {
		if (bt->status.link == FW89_BT_CONNECTED)
			device_open(bt, bt->status.peer);
		else if (bt->saved_count && !bt->count && bt->status.link == FW89_BT_DISCONNECTED)
			bt_activate(s, bt->saved_count + 1);
		else
			return false;
		return true;
	}
	if (bt->status.link != FW89_BT_LISTENING || key->role != FW89_ROLE_SOFT_RIGHT)
		return false;
	fw89_bluetooth_disconnect();
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_def bt_def = {
        .id = "bluetooth", .build = bt_build, .key = bt_key, .activate = bt_activate, .destroy = bt_destroy};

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
		hide_password(bt);
		if (bt->held) {
			bt->held = 0;
			fw89_bluetooth_gamepad(0, 0, 0);
		}
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
}
