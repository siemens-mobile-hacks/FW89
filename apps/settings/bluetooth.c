/* SPDX-License-Identifier: MIT */
/* Bluetooth discovery, pairing and single-peer services. */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/ssh.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/system/store.h>
#include <fw89/work.h>

#include "settings.h"

struct bt_screen {
	struct fw89_bluetooth_radio_status status;
	struct fw89_bluetooth_details details;
	bool pairing, adding, visible;
	unsigned options, selected, codec_choice, codecs;
	char local[64];
	unsigned page, pending, replace, retry;
	char codec[24], bitrate[24], baud_label[24], download[80];
	unsigned baud, trial;
	int poll;
	bool keys_only, automatic, querying, picking;
	unsigned selected_mode, parent;
	unsigned last, history, reported;
	uint8_t actions[14];
	unsigned action_count;
	char name[64];
	fw89_screen *detail;
	char secret[20];
	unsigned mode, held;
	fw89_screen *child;
	int ssh_stop; /* the worker that waits for the server's end */
	bool ssh_stopping;
	bool ssh_started; /* and it hasn't been seen to end */
	fw89_element waiting; /* the time on the waiting page, 0 on the others */
	fw89_screen *screen;
	char peer[18];
	char pairing_peer[18]; /* peer is the open page's, "" on My device */
	char saved[64 * 18], saved_names[64][64];
	uint8_t saved_modes[64], saved_kinds[64];
	unsigned saved_count, count, local_row;
	struct fw89_bt_device devices[FW89_BT_DEVICES];
	struct fw89_bt_device results[FW89_BT_DEVICES];
};

static bool active(const struct fw89_bluetooth_radio_status *st);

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
	"ui.bt_pair_only", "settings.bt_profiles", "files.send_bt",
	[FW89_BT_SPEAKER] = "settings.bt_speaker_name"
};

static const char *profile(unsigned mode) {
	return fw89_tr(mode <= FW89_BT_SPEAKER && profiles[mode] ? profiles[mode] : "settings.bluetooth");
}

enum { CONNECT, MODES, AUTOMATIC, REFRESH, MORE, RENEW, FORGET, STOP, CODEC, AUTO, SBC, AAC,
       SBC_HIGH, PROFILE };
enum { SERVICES, PERMISSIONS, MODE_LIST, OTHER, CODECS, LOCAL, SPEED };

static bool audio_device(unsigned kind) {
	return kind >= 4 && kind <= 6;
}

static unsigned device_icon(unsigned kind) {
	static const unsigned icons[] = {
		FW89_ICON_BLUETOOTH, FW89_ICON_LAPTOP, FW89_ICON_DEVICE_MOBILE,
		FW89_ICON_WIFI_HIGH, FW89_ICON_HEADPHONES, FW89_ICON_SPEAKER_HIGH,
		FW89_ICON_CAR, FW89_ICON_KEYBOARD, FW89_ICON_MOUSE, FW89_ICON_GAME_CONTROLLER,
		FW89_ICON_PRINTER
	};
	return icons[kind < sizeof(icons) / sizeof(icons[0]) ? kind : 0];
}

static const char *mode_label(unsigned mode) {
	return mode == FW89_BT_BROWSE || mode == FW89_BT_WRITE ?
	       fw89_tr("settings.bt_share_files") : profile(mode);
}

static const char *mode_description(unsigned mode) {
	switch (mode) {
	case FW89_BT_PAIR_ONLY: return fw89_tr("settings.bt_choose_mode");
	case FW89_BT_BROWSE: return fw89_tr("settings.bt_allow_read");
	case FW89_BT_WRITE: return fw89_tr("settings.bt_allow_write");
	default: return profile(mode);
	}
}

static const char *connect_hint(unsigned mode) {
	switch (mode) {
	case FW89_BT_PAIR_ONLY: return fw89_tr("settings.bt_choose_mode");
	case FW89_BT_JOIN: return fw89_tr("settings.bt_tether_first");
	case FW89_BT_HEADPHONES: return fw89_tr("settings.bt_phone_hint");
	case FW89_BT_SPEAKER: return fw89_tr("settings.bt_speaker_hint");
	case FW89_BT_GAMEPAD: return fw89_tr("settings.bt_host_hint");
	default: return fw89_tr("settings.bt_pc_hint");
	}
}

static bool finding(const struct bt_screen *bt) {
	return bt->querying || (bt->details.mode == FW89_BT_PROFILES &&
	       !strcmp(bt->peer, bt->status.peer));
}

static unsigned device_actions(struct bt_screen *bt) {
	static const unsigned order[] = {FW89_BT_BROWSE, FW89_BT_LOCAL, FW89_BT_REVERSE, FW89_BT_JOIN,
	                                 FW89_BT_GAMEPAD, FW89_BT_AUDIO, FW89_BT_HEADPHONES, FW89_BT_SPEAKER};
	unsigned n = 0, known = (bt->history | bt->reported) & (255 | (1u << FW89_BT_SPEAKER));
	bool headset = audio_device(bt->options >> 4) ||
	               (!bt->options && known == (1u << FW89_BT_HEADPHONES));
	if (bt->selected_mode == FW89_BT_PAIR_ONLY && headset)
		bt->selected_mode = FW89_BT_HEADPHONES;
	if (bt->page == PERMISSIONS) {
		bt->actions[n++] = PROFILE + FW89_BT_BROWSE;
		bt->actions[n++] = PROFILE + FW89_BT_WRITE;
	} else if (bt->page == CODECS) {
		static const unsigned choices[] = {AUTO, SBC, SBC_HIGH, AAC};
		for (unsigned i = 0; i < sizeof(choices) / sizeof(choices[0]); i++)
			if (bt->codecs & (1u << (choices[i] - AUTO)))
				bt->actions[n++] = choices[i];
	} else if (bt->page == SERVICES) {
		bool connected = active(&bt->status) && !strcmp(bt->peer, bt->status.peer);
		bt->actions[n++] = connected && bt->details.mode == bt->selected_mode ? STOP : CONNECT;
		bool playing = bt->actions[0] == STOP && bt->details.rate && bt->details.mode != FW89_BT_SPEAKER;
		bt->actions[n++] = MODES;
		if (playing || (bt->selected_mode == FW89_BT_HEADPHONES && (bt->options & 3)))
			bt->actions[n++] = CODEC;
		bt->actions[n++] = AUTOMATIC;
		bt->actions[n++] = RENEW;
		bt->actions[n++] = FORGET;
	} else {
		if (bt->selected_mode != FW89_BT_PAIR_ONLY)
			known |= 1u << bt->selected_mode;
		if (known & (1u << FW89_BT_WRITE))
			known |= 1u << FW89_BT_BROWSE;
		bool hidden = false;
		for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
			unsigned mode = order[i];
			if (headset && mode != FW89_BT_HEADPHONES && mode != FW89_BT_SPEAKER)
				continue;
			bool other = known && !(known & (1u << mode));
			hidden |= other;
			if (other == (bt->page == OTHER))
				bt->actions[n++] = PROFILE + mode;
		}
		if (bt->page == MODE_LIST) {
			bt->actions[n++] = REFRESH;
			if (hidden)
				bt->actions[n++] = MORE;
		}
	}
	return n;
}

static void device_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_data(s);
	unsigned id = bt->actions[row];
	r->tail = FW89_ROW_TAIL_ARROW;
	if (id == CODEC && bt->actions[0] == STOP && bt->details.rate) {
		r->label = bt->codec;
		r->second_line = bt->bitrate[0] ? bt->bitrate : NULL;
		r->label_scrolls = true;
		r->second_line_scrolls = true;
		if (!(bt->options & 3))
			r->tail = FW89_ROW_TAIL_NONE;
	} else if (id == CODEC || (id >= AUTO && id <= SBC_HIGH)) {
		unsigned current = bt->codec_choice;
		unsigned choice = id == CODEC ? current : id - AUTO;
		const char *label = choice == 1 ? "SBC" : choice == 2 ? "AAC" :
		                    choice == 3 ? fw89_tr("settings.bt_sbc_high") : fw89_tr("settings.bt_default");
		r->label = id == CODEC ? fw89_tr("settings.bt_codec") : label;
		r->second_line = id == CODEC ? label : fw89_tr(choice == 3 ? "settings.bt_sbc_better" :
		         choice == 2 ? "settings.bt_cpu" :
		         choice == 1 ? "settings.bt_sbc_standard" : "settings.bt_recommended");
		if (id != CODEC) {
			r->tail = FW89_ROW_TAIL_RADIO;
			r->on = choice == current;
		}
	} else if (id == AUTOMATIC) {
		r->label = fw89_tr("settings.bt_auto");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = bt->automatic;
		r->second_line = fw89_tr("settings.bt_auto_range");
	} else if (id == CONNECT) {
		r->label = fw89_tr("settings.bt_connect");
		r->second_line = finding(bt) ? fw89_tr("settings.bt_finding") : connect_hint(bt->selected_mode);
		r->icon = FW89_ICON_BLUETOOTH;
		r->tail = FW89_ROW_TAIL_NONE;
	} else if (id == MODES) {
		r->label = fw89_tr("settings.bt_mode");
		r->second_line_scrolls = true;
		r->second_line = mode_description(bt->selected_mode);
	} else if (id == MORE) {
		r->label = fw89_tr("settings.bt_more");
		r->second_line = fw89_tr("settings.bt_unconfirmed");
	} else if (id == STOP) {
		r->label = fw89_tr(bt->status.link == FW89_BT_CONNECTED ? "settings.bt_disconnect" : "ui.cancel");
		r->second_line = profile(bt->details.mode);
	} else if (id == REFRESH) {
		r->icon = FW89_ICON_ARROWS_CLOCKWISE;
		r->tail = FW89_ROW_TAIL_NONE;
		r->label_scrolls = true;
		r->label = fw89_tr(finding(bt) ? "settings.bt_finding" : "settings.bt_profiles");
		r->second_line = fw89_tr("settings.bt_refresh");
	} else if (id == RENEW || id == FORGET) {
		r->label = fw89_tr(id == RENEW ? "settings.bt_renew" : "settings.bt_forget");
		r->second_line = id == FORGET ? bt->peer : NULL;
	} else {
		static const char *const hints[] = {
			"settings.bt_join_hint", "settings.bt_share_hint", "settings.bt_access_write",
			"settings.bt_local_hint", "settings.bt_reverse_hint", "settings.bt_host_hint",
			"settings.bt_pc_hint", "settings.bt_phone_hint", "settings.bt_pair_hint",
			[FW89_BT_SPEAKER] = "settings.bt_speaker_hint"
		};
		unsigned mode = id - PROFILE;
		bool files = mode == FW89_BT_BROWSE && bt->page != PERMISSIONS;
		r->label = files ? mode_label(mode) : profile(mode);
		r->second_line = fw89_tr(mode == FW89_BT_BROWSE && !files ? "settings.bt_access_read" : hints[mode]);
		if (files) {
			if (bt->selected_mode == FW89_BT_BROWSE || bt->selected_mode == FW89_BT_WRITE)
				r->second_line = profile(bt->selected_mode);
		} else {
			r->tail = FW89_ROW_TAIL_RADIO;
			r->on = bt->selected_mode == mode;
		}
	}
}

static const char *const local_labels[] = {
	"settings.bt_name", "settings.bt_address", "settings.bt_visible", "settings.bt_speed"
};

#ifdef FW89_SGOLD_FULL
static const unsigned speeds[] = {115200, 230400, 460800};
static const char *const speed_labels[] = {"115200", "230400", "460800"};
#define RECOMMENDED_BAUD 460800
#else
static const unsigned speeds[] = {115200, 921600, 1500000, 1625000, 2000000, 3000000, 3250000};
static const char *const speed_labels[] = {"115200", "921600", "1500000", "1625000", "2000000", "3000000", "3250000"};
#define RECOMMENDED_BAUD 1625000
#endif

static unsigned speed_focus(unsigned baud) {
	for (unsigned i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++)
		if (speeds[i] == baud)
			return i;
	return 0;
}

static void speed_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct bt_screen *bt = fw89_screen_data(s);
	r->label = speed_labels[i];
	r->second_line = fw89_tr(bt->trial == speeds[i] ? "settings.bt_testing" :
	                 speeds[i] == RECOMMENDED_BAUD ? "settings.bt_recommended" : "settings.bt_session");
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = bt->baud == speeds[i];
	if (bt->trial)
		r->dimmed = true;
}

static void local_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_data(s);
	r->label = fw89_tr(local_labels[i]);
	r->second_line_scrolls = true;
	if (i == 0) {
		r->second_line = bt->local;
		r->tail = FW89_ROW_TAIL_ARROW;
	} else if (i == 1)
		r->second_line = bt->status.address;
	else if (i == 2) {
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = bt->visible;
	} else {
		r->second_line = bt->baud ? bt->baud_label : fw89_tr("settings.bt_testing");
		r->tail = FW89_ROW_TAIL_ARROW;
	}
}

static bool rename_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	*why = !text[strspn(text, " ")] ? fw89_tr("settings.bt_no_name") :
	       strlen(text) > 63 ? fw89_tr("settings.bt_long_name") :
	       fw89_bluetooth_local(NULL, text, -1) < 0 ? fw89_tr("settings.bt_save_error") : NULL;
	return !*why;
}

static void device_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	fw89_bluetooth_get_radio_status(&bt->status);
	fw89_bluetooth_details(&bt->details);
	if (bt->page == LOCAL || bt->page == SPEED) {
		int baud = fw89_bluetooth_speed(0);
		bt->baud = baud > 0 ? baud : 0;
		snprintf(bt->baud_label, sizeof(bt->baud_label), "%u", bt->baud);
		if (bt->page == SPEED) {
			fw89_screen_set_title(s, fw89_tr("settings.bt_speed"));
			fw89_screen_set_list(s, sizeof(speeds) / sizeof(speeds[0]), FW89_ROW_DOUBLE, speed_row, speed_focus(bt->baud));
			fw89_screen_set_softkeys(s, NULL, bt->trial ? FW89_ICON_NONE : FW89_ICON_CHECK, fw89_tr("ui.back"));
			return;
		}
		bt->visible = fw89_bluetooth_local(bt->local, NULL, -1) == 1;
		fw89_screen_set_title(s, fw89_tr("settings.bt_my"));
		fw89_screen_set_list(s, sizeof(local_labels) / sizeof(local_labels[0]),
		          FW89_ROW_DOUBLE, local_row, 0);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
		return;
	}
	int options = fw89_bluetooth_options(bt->peer, -1);
	bt->options = options < 0 ? 0 : (unsigned)options;
	bt->codec_choice = (bt->options >> 2) & 3;
	if (bt->codec_choice == 1) {
		int exact = fw89_bluetooth_options(bt->peer, -2);
		if (exact == 3)
			bt->codec_choice = exact;
	}
	int codecs = fw89_bluetooth_options(bt->peer, -3);
	bt->codecs = codecs < 0 ? 1 : (unsigned)codecs;
	preferences(bt, -1);
	int selected = fw89_bluetooth_mode(bt->peer, -1);
	bt->selected_mode = selected < 0 ? FW89_BT_PAIR_ONLY : selected;
	if (bt->details.rate) {
		bt->bitrate[0] = 0;
		if (bt->details.kbps)
			snprintf(bt->bitrate, sizeof(bt->bitrate), "%u %s", bt->details.kbps, fw89_tr("settings.bt_kbps"));
		snprintf(bt->codec, sizeof(bt->codec), "%s · %s %s", bt->details.aac ? "AAC" : "SBC",
		         bt->details.rate == 44100 ? "44.1" : "48", fw89_tr("settings.bt_khz"));
	}
	const char *peer = bt->name[0] ? bt->name : bt->peer;
	fw89_screen_set_title(s, bt->page == PERMISSIONS ? fw89_tr("settings.bt_share_files") :
	              bt->page == MODE_LIST ? fw89_tr("settings.bt_mode") :
	              bt->page == OTHER ? fw89_tr("settings.bt_more") :
	              bt->page == CODECS ? fw89_tr("settings.bt_codec") : peer);
	/* A row that came or went must not put the focus on another action. */
	unsigned focus = fw89_list_focused_row(s);
	unsigned id = focus < bt->action_count ? bt->actions[focus] : CONNECT;
	bt->action_count = device_actions(bt);
	for (focus = 0; focus < bt->action_count && bt->actions[focus] != id;)
		focus++;
	fw89_screen_set_list(s, bt->action_count, FW89_ROW_DOUBLE, device_row, 0);
	if (focus < bt->action_count)
		fw89_list_set_focused_row(s, focus);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void page(fw89_screen *s, unsigned id) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->page = id;
	fw89_screen_rebuild(s);
	fw89_list_set_focused_row(s, 0);
}

static const char *failure(int rc) {
	const char *key;
	switch (-rc) {
	case EBUSY: key = "settings.bt_idle_hint"; break;
	case ENOSPC: key = "settings.bt_full"; break;
	case ENOENT: key = "settings.bt_missing"; break;
	case ETIMEDOUT: key = "settings.bt_timeout"; break;
	case ECONNREFUSED: key = "settings.bt_refused"; break;
	case ECONNRESET: key = "settings.bt_lost"; break;
	case ENOTSUP: key = "settings.bt_unsupported"; break;
	case EPROTO: key = "settings.bt_protocol"; break;
	case ENOMEM: key = "settings.bt_memory"; break;
	case EACCES: key = "settings.bt_rejected"; break;
	case EADDRNOTAVAIL: key = "settings.bt_no_ip"; break;
	case EIO: key = "settings.bt_radio_error"; break;
	default: key = "settings.bt_link_failed"; break;
	}
	return fw89_tr(key);
}

/* Of a link that ended by itself: busy is then the phone's one way to the Internet. */
static const char *link_title(int error) {
	return error == -EBUSY ? fw89_tr("settings.bt_link_failed") : failure(error);
}

static const char *link_why(int error) {
	return error == -EBUSY ? fw89_tr("settings.bt_usb_internet") : failure(error);
}

static void change_service(fw89_screen *s, bool accept) {
	if (!accept)
		return;
	struct bt_screen *bt = fw89_screen_data(s);
	int rc = fw89_bluetooth_start(bt->peer, bt->pending, NULL, bt->replace);
	if (rc < 0) {
		fw89_error_show(failure(rc));
		return;
	}
	if (bt->pending == FW89_BT_PROFILES) {
		bt->querying = true;
		fw89_screen_rebuild(s);
		return;
	}
	bt->pairing = bt->pending == FW89_BT_PAIR_ONLY;
	memcpy(bt->pairing_peer, bt->peer, sizeof(bt->peer));
	if (!bt->pairing)
		bt->adding = false;
	fw89_screen_pop(s);
	fw89_screen_rebuild(bt->screen);
	fw89_list_set_focused_row(bt->screen, 1);
}

static void begin_service(fw89_screen *s, unsigned mode) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->pending = mode;
	fw89_bluetooth_details(&bt->details);
	bt->replace = bt->details.session;
	if (!bt->replace) {
		change_service(s, true);
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .title = fw89_tr("settings.bt_change"),
	        .subject = bt->details.name[0] ? bt->details.name : bt->status.peer,
	        .text = fw89_tr("settings.bt_end_link"),
	        .accept_label = fw89_tr("settings.bt_switch_now"), .dismiss_label = fw89_tr("ui.cancel"), .answered = change_service};
	fw89_dialog_show(s, &d);
}

static bool device_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type != FW89_KEY_PRESS)
		return false;
	struct bt_screen *bt = fw89_screen_data(s);
	if (key->role == FW89_KEY_ROLE_SOFT_RIGHT && bt->page != SERVICES && bt->page != LOCAL) {
		if (bt->page == SPEED) {
			page(s, LOCAL);
			fw89_list_set_focused_row(s, 3);
			return true;
		}
		unsigned parent = bt->page == OTHER ? MODE_LIST : bt->page == PERMISSIONS ? bt->parent : SERVICES;
		page(s, parent);
		return true;
	}
	return false;
}

static void forget_done(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct bt_screen *bt = fw89_screen_data(s);
	if (fw89_bluetooth_bond(bt->peer, true) < 0) {
		fw89_error_show(fw89_tr("settings.bt_idle_hint"));
		return;
	}
	bt->adding = false;
	fw89_screen_pop(s);
	fw89_screen_rebuild(bt->screen);
}

static void device_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (bt->page == SPEED) {
		if (bt->trial || speeds[row] == bt->baud)
			return;
		int rc = fw89_bluetooth_speed(speeds[row]);
		if (rc < 0)
			fw89_error_show(failure(rc));
		else {
			bt->trial = speeds[row];
			fw89_screen_rebuild(s);
		}
		return;
	}
	if (bt->page == LOCAL) {
		if (row == 3) {
			bt->page = SPEED;
			fw89_screen_rebuild(s);
			fw89_list_set_focused_row(s, speed_focus(bt->baud));
		} else if (!row) {
			struct fw89_editor_definition def = {.title = fw89_tr("settings.bt_name"), .text = bt->local,
			                              .max_characters = 63, .done = rename_done};
			fw89_editor_push(fw89_screen_app(s), &def, NULL);
		} else if (row == 2) {
			if (fw89_bluetooth_local(NULL, NULL, !bt->visible) < 0)
				fw89_error_show(fw89_tr("settings.bt_save_error"));
			fw89_screen_rebuild(s);
		}
		return;
	}
	unsigned id = bt->actions[row];
	if (id == FORGET) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING, .title = fw89_tr("settings.bt_unpair"),
		        .subject = bt->name[0] ? bt->name : bt->peer, .accept_label = fw89_tr("settings.bt_forget"),
		        .dismiss_label = fw89_tr("ui.cancel"), .answered = forget_done};
		fw89_dialog_show(s, &d);
		return;
	}
	if (id == CODEC) {
		if (bt->options & 3)
			page(s, CODECS);
		return;
	}
	if (id >= AUTO && id <= SBC_HIGH) {
		unsigned choice = id - AUTO;
		bool changed = choice != bt->codec_choice;
		if (changed && fw89_bluetooth_options(bt->peer, choice) < 0) {
			fw89_error_show(fw89_tr("settings.bt_save_error"));
			return;
		}
		page(s, SERVICES);
		if (changed && bt->status.link == FW89_BT_CONNECTED && bt->details.mode == FW89_BT_HEADPHONES &&
		    !strcmp(bt->peer, bt->status.peer)) {
			bt->replace = bt->details.session;
			bt->pending = FW89_BT_HEADPHONES;
			change_service(s, true);
		}
		return;
	}
	if (id == CONNECT || id == MODES || id == MORE) {
		if (id == CONNECT && bt->selected_mode != FW89_BT_PAIR_ONLY)
			begin_service(s, bt->selected_mode);
		else {
			if (id != MORE)
				bt->picking = id == CONNECT;
			page(s, id == MORE ? OTHER : MODE_LIST);
		}
		return;
	}
	if (id >= PROFILE) {
		unsigned mode = id - PROFILE;
		if (mode == FW89_BT_BROWSE && bt->page != PERMISSIONS) {
			bt->parent = bt->page;
			page(s, PERMISSIONS);
			return;
		}
		if (fw89_bluetooth_mode(bt->peer, mode) < 0) {
			fw89_error_show(fw89_tr("settings.bt_save_error"));
			return;
		}
		page(s, SERVICES);
		if (bt->picking)
			begin_service(s, mode);
		return;
	}
	if (id == REFRESH || id == RENEW) {
		if (id == RENEW || !finding(bt))
			begin_service(s, id == REFRESH ? FW89_BT_PROFILES : FW89_BT_PAIR_ONLY);
		return;
	}
	int rc = id == AUTOMATIC ? preferences(bt, !bt->automatic) :
	         fw89_bluetooth_disconnect();
	if (rc < 0)
		fw89_error_show(failure(rc));
	else if (id == STOP) {
		fw89_screen_pop(s);
		fw89_screen_rebuild(bt->screen);
		return;
	}
	fw89_screen_rebuild(s);
}

static void device_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->detail = NULL;
	bt->querying = bt->picking = false;
}

static const struct fw89_screen_definition device_def = {
	.id = "bt-device", .build = device_build, .key = device_key,
	.row_chosen = device_activate, .destroy = device_destroy};

static void device_open(struct bt_screen *bt, const char *peer) {
	if (bt->detail) /* one at a time: they share bt */
		fw89_screen_pop(bt->detail);
	bt->page = peer ? SERVICES : LOCAL;
	bt->action_count = 0;
	bt->last = bt->history = bt->reported = 0;
	bt->name[0] = 0;
	snprintf(bt->peer, sizeof(bt->peer), "%s", peer ? peer : "");
	for (unsigned i = 0; i < bt->count; i++)
		if (peer && !strcmp(bt->devices[i].address, peer))
			memcpy(bt->name, bt->devices[i].name, sizeof(bt->name));
	bt->detail = fw89_screen_push(fw89_screen_app(bt->screen), &device_def, bt);
}


static void hide_password(struct bt_screen *bt) {
	volatile char *p = bt->secret;
	for (unsigned i = 0; i < sizeof(bt->secret); i++)
		p[i] = 0;
}

static void pad_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.bt_pad"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
	fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP, FW89_TEXT_BODY, FW89_COLOR_TEXT, fw89_tr("settings.bt_pad_help"));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool pad_key(fw89_screen *s, const struct fw89_key *key) {
	struct bt_screen *bt = fw89_screen_data(s);
	int digit = fw89_key_digit(key);
	unsigned mask;
	switch (key->role) {
	case FW89_KEY_ROLE_LEFT: mask = 256; break;
	case FW89_KEY_ROLE_RIGHT: mask = 512; break;
	case FW89_KEY_ROLE_UP: mask = 1024; break;
	case FW89_KEY_ROLE_DOWN: mask = 2048; break;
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
	fw89_bluetooth_send_gamepad_state(x, y, bt->held & 255);
	return true;
}

static void pad_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->held = 0;
	bt->child = NULL;
	fw89_bluetooth_send_gamepad_state(0, 0, 0);
}

static const struct fw89_screen_definition pad_def = {
	.id = "bt-pad", .build = pad_build, .key = pad_key, .destroy = pad_destroy};

static void ssh_row(fw89_screen *s, unsigned row, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (!row) {
		r->label = fw89_tr("settings.ssh");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = bt->status.ssh;
		r->second_line = fw89_tr(!bt->status.ssh ? "settings.ssh_info" : bt->ssh_stopping ? "settings.ssh_stopping" : "settings.ssh_running");
	} else if (row == 1) {
		r->label = fw89_tr("settings.ssh_password");
		r->on = !bt->keys_only;
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->second_line = fw89_tr(bt->keys_only ? "settings.ssh_keys" : "settings.ssh_both");
		if (bt->status.ssh)
			r->dimmed = true;
	} else if (row == 2) {
		r->label = fw89_tr(bt->secret[0] ? "settings.ssh_hide" : "settings.ssh_show");
		r->second_line = bt->secret[0] ? bt->secret : NULL;
		r->second_line_scrolls = true;
	} else {
		r->label = fw89_tr("settings.ssh_generate");
		if (bt->status.ssh)
			r->dimmed = true;
	}
}

static void ssh_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	fw89_bluetooth_get_radio_status(&bt->status);
	bt->ssh_stopping &= bt->status.ssh;
	int only = fw89_bluetooth_ssh_control(FW89_SSH_KEYS_ONLY, NULL);
	if (only >= 0) /* or it is being stopped */
		bt->keys_only = only;
	fw89_screen_set_title(s, fw89_tr("settings.ssh"));
	fw89_screen_set_list(s, bt->keys_only ? 2 : 4, FW89_ROW_DOUBLE, ssh_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static int ssh_stop_run(int id, void *context) {
	(void)id;
	(void)context;
	return fw89_bluetooth_ssh_control(FW89_SSH_STOP, NULL);
}

static void ssh_stop_done(int rc, void *context) {
	struct bt_screen *bt = context;
	bt->ssh_stop = 0;
	if (rc < 0)
		fw89_error_show(fw89_tr("settings.ssh_busy"));
	if (bt->child)
		fw89_screen_rebuild(bt->child);
}

static void ssh_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (bt->ssh_stop)
		return;
	bool visible = bt->secret[0];
	hide_password(bt);
	int rc = 0;
	if (row == 0 && bt->status.ssh) {
		const struct fw89_work_definition stop = {.run = ssh_stop_run, .done = ssh_stop_done};
		int id = fw89_work_start(fw89_screen_app(s), &stop, bt);
		if (id > 0)
			bt->ssh_stop = id;
		else
			rc = id;
		bt->ssh_stopping = id > 0;
	} else if (row == 0) {
		rc = fw89_bluetooth_ssh_control(FW89_SSH_START, NULL);
		bt->ssh_started = rc >= 0;
	} else if (row == 2) {
		if (!visible)
			rc = fw89_bluetooth_ssh_control(FW89_SSH_SHOW, bt->secret);
	} else if (bt->status.ssh) {
		fw89_error_show(fw89_tr("settings.ssh_stop"));
	} else if (row == 1) {
		rc = fw89_bluetooth_ssh_control(FW89_SSH_TOGGLE_PASSWORD, NULL);
	} else {
		rc = fw89_bluetooth_ssh_control(FW89_SSH_GENERATE, NULL);
		if (!rc)
			rc = fw89_bluetooth_ssh_control(FW89_SSH_SHOW, bt->secret);
	}
	if (rc < 0) {
		const char *msg = rc == -ENOPKG ? "settings.ssh_get" :
		                  rc == -ENOENT && row == 2 ? "settings.ssh_empty" :
		                  bt->keys_only ? "settings.ssh_no_keys" : "settings.bt_ssh_error";
		fw89_error_show(fw89_tr(msg));
	}
	fw89_screen_rebuild(s);
}

static void ssh_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->child = NULL;
	hide_password(bt);
}

static const struct fw89_screen_definition ssh_def = {
	.id = "bt-ssh", .build = ssh_build, .row_chosen = ssh_activate, .destroy = ssh_destroy};

static bool active(const struct fw89_bluetooth_radio_status *st) {
	return st->state == FW89_BT_READY && st->link != FW89_BT_DISCONNECTED &&
	       st->link != FW89_BT_LINK_ERROR;
}

static const char *link_text(const struct fw89_bluetooth_radio_status *st) {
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
			return link_title(st->link_error);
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

void bt_summary(char *out, size_t size) {
	struct fw89_bluetooth_radio_status st;
	fw89_bluetooth_get_radio_status(&st);
	if (!active(&st)) {
		snprintf(out, size, "%s", bt_state(st.state));
		return;
	}
	struct fw89_bluetooth_details details;
	fw89_bluetooth_details(&details);
	const char *peer = details.name[0] ? details.name : st.peer;
	snprintf(out, size, "%s%s%s", link_text(&st), *peer ? " · " : "", peer);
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
	if (bt->status.link == FW89_BT_CONNECTED && (row == 1 || row == 2))
		return 3 - row;
	return row;
}

static void bt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct bt_screen *bt = fw89_screen_data(s);
	const struct fw89_bluetooth_radio_status *st = &bt->status;
	i = row_id(bt, i);
	if (i == 0) {
		r->label = fw89_tr("settings.bluetooth");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = st->state == FW89_BT_READY || st->state == FW89_BT_SCANNING;
		r->second_line = bt_state(st->state == FW89_BT_SCANNING ? FW89_BT_READY : st->state);
		if (st->state == FW89_BT_STARTING || st->state == FW89_BT_STOPPING)
			r->dimmed = true;
	} else if (i == 1 && (active(st) || st->link == FW89_BT_LINK_ERROR)) {
		r->label = link_text(st);
		if (st->link == FW89_BT_LINK_ERROR)
			r->second_line = fw89_tr("settings.bt_retry");
		else if (st->link == FW89_BT_DISCONNECTING)
			r->dimmed = true;
		else {
			r->label = fw89_tr(st->link == FW89_BT_CONNECTED ? "settings.bt_disconnect" : "ui.cancel");
			r->second_line = st->link == FW89_BT_CONNECTED && bt->mode == FW89_BT_GAMEPAD ?
			         fw89_tr("settings.bt_pad") : st->peer;
		}
	} else if (i == 5 && st->link == FW89_BT_CONNECTED && st->ip[0]) {
		r->label = fw89_tr("settings.ssh");
		if (fw89_store_has("ssh")) {
			r->tail = FW89_ROW_TAIL_TOGGLE;
			r->on = st->ssh;
			r->second_line = fw89_tr(st->ssh ? "settings.ssh_running" : "settings.ssh_manage");
		} else
			r->second_line = fw89_tr("settings.ssh_missing");
	} else if (active(st) && i == 2) {
		r->label = link_text(st);
		r->second_line = bt->details.name[0] ? bt->details.name : st->peer;
		if (bt->download[0])
			r->second_line = bt->download;
		if (st->link == FW89_BT_CONNECTED)
			r->tail = FW89_ROW_TAIL_ARROW;
	} else if (active(st) && st->ip[0]) {
		bool router = i == 6 || (i == 4 && !bt->details.peer_ip[0] && bt->details.gateway[0]);
		r->label = fw89_tr(i == 3 ? "settings.bt_ip" : router ? "settings.bt_gateway" : "settings.bt_peer_ip");
		r->second_line = i == 3 ? st->ip : router ? bt->details.gateway :
		         bt->details.peer_ip[0] ? bt->details.peer_ip : fw89_tr("settings.bt_unknown_ip");
	} else if (active(st)) {
		r->label = fw89_tr("settings.bt_active");
		r->second_line = profile(bt->mode);
		r->tail = FW89_ROW_TAIL_ARROW;
	}
}

static void saved_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	r->kind = FW89_ROW_DOUBLE;
	r->label_scrolls = true;
	r->second_line_scrolls = true;
	struct bt_screen *bt = fw89_screen_data(s);
	if (i < bt->local_row) {
		if (i == 1 && !active(&bt->status)) {
			r->label = fw89_tr("settings.bt_add_device");
			r->second_line = fw89_tr("settings.bt_nearby");
			r->tail = FW89_ROW_TAIL_ARROW;
		} else {
			bt_row(s, i, r);
		}
		return;
	}
	r->tail = FW89_ROW_TAIL_ARROW;
	if (i == bt->local_row) {
		r->label = fw89_tr("settings.bt_my");
		r->second_line = bt->local;
	} else if (i == bt->local_row + 1) {
		r->kind = FW89_ROW_SECTION;
		r->tail = FW89_ROW_TAIL_NONE;
		r->label = fw89_tr("settings.bt_known");
	} else {
		unsigned j = i - bt->local_row - 2;
		const char *addr = bt->saved + 18 * j;
		r->label = bt->saved_names[j][0] ? bt->saved_names[j] : addr;
		r->second_line = active(&bt->status) && !strcmp(addr, bt->status.peer) ?
		         link_text(&bt->status) : bt->saved_modes[j] != FW89_BT_PAIR_ONLY ? mode_label(bt->saved_modes[j]) :
		         fw89_tr("settings.bt_paired");
		r->icon = device_icon(bt->saved_kinds[j]);
	}
}

/* The bonds, the peer of the link first. */
static void load_saved(struct bt_screen *bt) {
	bt->saved_count = fw89_bluetooth_bonds(bt->saved, sizeof(bt->saved));
	if (!active(&bt->status))
		return;
	for (unsigned i = 1; i < bt->saved_count; i++) {
		char *addr = bt->saved + 18 * i;
		if (strcmp(addr, bt->status.peer))
			continue;
		memmove(bt->saved + 18, bt->saved, 18 * i);
		memcpy(bt->saved, bt->status.peer, 18);
		return;
	}
}

/* Both lists end with My device and the same selectable Known devices section. */
static void device_list(fw89_screen *s, struct bt_screen *bt, unsigned prefix) {
	bt->local_row = prefix;
	fw89_bluetooth_local(bt->local, NULL, -1);
	for (unsigned i = 0; i < bt->saved_count; i++) {
		bt->saved_names[i][0] = 0;
		int options = fw89_bluetooth_options(bt->saved + 18 * i, -1);
		bt->saved_kinds[i] = options < 0 ? 0 : options >> 4;
		int mode = fw89_bluetooth_mode(bt->saved + 18 * i, -1);
		bt->saved_modes[i] = mode < 0 ? FW89_BT_PAIR_ONLY : mode;
		fw89_bluetooth_preferences(bt->saved + 18 * i, -1, NULL, NULL, NULL,
		                            bt->saved_names[i], sizeof(bt->saved_names[i]));
	}
	unsigned rows = prefix + 1 + (bt->saved_count ? bt->saved_count + 1 : 0);
	fw89_screen_set_list(s, rows, FW89_ROW_MIXED, saved_row, 0);
}

static void nearby_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (!i) {
		bool running = bt->status.state == FW89_BT_SCANNING;
		r->label = fw89_tr(running ? "settings.bt_scanning" : "settings.bt_again");
		r->second_line = fw89_tr(running ? "settings.bt_stop_search" : bt->count ?
		                 "settings.bt_select" : "settings.bt_empty");
		return;
	}
	const struct fw89_bt_device *d = &bt->devices[i - 1];
	int type = fw89_bluetooth_options(d->address, -1) >> 4;
	r->icon = device_icon(type);
	r->label = d->name[0] ? d->name : d->address;
	r->label_scrolls = true;
	r->second_line = type == 4 ? profile(FW89_BT_HEADPHONES) : type == 1 ? fw89_tr("settings.bt_computer") :
	         type == 2 ? fw89_tr("settings.bt_mobile") : d->name[0] ? d->address : NULL;
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void bt_poll(void *ctx);

/* The status snapshot only contains the first eight devices. */
static bool nearby_changed(struct bt_screen *bt) {
	unsigned count = fw89_bluetooth_devices(bt->results, FW89_BT_DEVICES), n = 0;
	for (unsigned i = 0; i < count; i++) {
		unsigned j = 0;
		while (j < bt->saved_count && strcmp(bt->saved + 18 * j, bt->results[i].address))
			j++;
		if (j == bt->saved_count)
			bt->results[n++] = bt->results[i];
	}
	if (n == bt->count && !memcmp(bt->results, bt->devices, n * sizeof(*bt->devices)))
		return false;
	bt->count = n;
	memcpy(bt->devices, bt->results, n * sizeof(*bt->devices));
	return true;
}

static const char *waiting_text(const struct bt_screen *bt, char out[48]) {
	snprintf(out, 48, "%s %u:%02u", fw89_tr("settings.bt_waiting"), bt->details.seconds / 60, bt->details.seconds % 60);
	return out;
}

static void bt_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->waiting = 0;
	fw89_bluetooth_get_radio_status(&bt->status);
	if (!bt->adding)
		bt->count = fw89_bluetooth_devices(bt->devices, FW89_BT_DEVICES);
	fw89_bluetooth_details(&bt->details);
	bt->mode = bt->details.mode;
	enum fw89_bt_state state = bt->status.state;
	if (bt_busy(state) || state == FW89_BT_READY) {
		if (bt->poll <= 0)
			bt->poll = fw89_timer_start_repeating(fw89_screen_app(s), 400, bt_poll, s);
	} else {
		fw89_timer_stop(bt->poll);
		bt->poll = 0;
	}
	bool on = state == FW89_BT_READY || state == FW89_BT_SCANNING;
	bool sharing = bt->mode == FW89_BT_BROWSE || bt->mode == FW89_BT_WRITE;
	bt->download[0] = 0;
	if (sharing && bt->status.link == FW89_BT_CONNECTED && bt->details.get_percent)
		snprintf(bt->download, sizeof(bt->download), "%u%%  %.63s", bt->details.get_percent,
		         bt->details.name[0] ? bt->details.name : bt->status.peer);
	const char *title = sharing ? fw89_tr("settings.bt_share_files") : profile(bt->mode);
	fw89_screen_set_title(s, bt->status.link == FW89_BT_CONNECTED ? title : fw89_tr("settings.bluetooth"));
	if (!active(&bt->status)) {
		bt->saved_count = on ? fw89_bluetooth_bonds(bt->saved, sizeof(bt->saved)) : 0;
		if (bt->adding && on) {
			nearby_changed(bt);
			fw89_screen_set_title(s, fw89_tr("settings.bt_add_device"));
			fw89_screen_set_list(s, bt->count + 1, FW89_ROW_DOUBLE, nearby_row, 0);
			fw89_screen_set_softkeys(s, fw89_tr(state == FW89_BT_SCANNING ? "settings.bt_stop" :
			              "settings.bt_again"), FW89_ICON_CHECK, fw89_tr("ui.back"));
		} else {
			bt->adding = false;
			if (on)
				device_list(s, bt, 2);
			else
				fw89_screen_set_list(s, 1, FW89_ROW_DOUBLE, bt_row, 0);
			fw89_screen_set_softkeys(s, NULL, bt_busy(state) ? FW89_ICON_NONE : FW89_ICON_CHECK, fw89_tr("ui.back"));
		}
		return;
	}
	if (bt->status.link == FW89_BT_LISTENING && state == FW89_BT_READY) {
		const char *hint = sharing ? "settings.bt_wait_files" :
		                   bt->mode == FW89_BT_LOCAL ? "settings.bt_wait_net" :
		                   bt->mode == FW89_BT_REVERSE ? "settings.bt_wait_reverse" :
		                   bt->mode == FW89_BT_SPEAKER ? "settings.bt_wait_speaker" :
		                   bt->mode == FW89_BT_GAMEPAD ? "settings.bt_wait_pad" : "settings.bt_wait_audio";
		fw89_screen_set_title(s, title);
		fw89_element root = fw89_screen_set_panel(s, FW89_GAP_S);
		fw89_panel_add_text(s, root, FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY_STRONG, FW89_COLOR_TEXT,
		             bt->details.name[0] ? bt->details.name : bt->status.peer);
		fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP, FW89_TEXT_CAPTION, FW89_COLOR_TEXT, fw89_tr(hint));
		fw89_bluetooth_local(bt->local, NULL, -1);
		fw89_panel_add_text(s, root, FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY_STRONG, FW89_COLOR_ACCENT, bt->local);
		char text[48];
		bt->waiting = fw89_panel_add_text(s, root, 0, FW89_TEXT_CAPTION, FW89_COLOR_ACCENT, waiting_text(bt, text));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.cancel"));
		return;
	}
	unsigned count = sharing ? 3 : 4;
	if (bt->status.link == FW89_BT_CONNECTED && bt->status.ip[0])
		count = 6 + (bt->details.peer_ip[0] && bt->details.gateway[0] &&
		             strcmp(bt->details.peer_ip, bt->details.gateway));
	load_saved(bt);
	device_list(s, bt, count);
	fw89_screen_set_softkeys(s, NULL, state == FW89_BT_STARTING || state == FW89_BT_STOPPING
	                       ? FW89_ICON_NONE : FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void retry_link(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct bt_screen *bt = fw89_screen_data(s);
	int rc = fw89_bluetooth_start(bt->peer, bt->retry, NULL, 0);
	if (rc < 0) {
		fw89_error_show(failure(rc));
		return;
	}
	bt->pairing = bt->retry == FW89_BT_PAIR_ONLY;
	memcpy(bt->pairing_peer, bt->peer, sizeof(bt->peer));
	fw89_screen_rebuild(s);
	fw89_list_set_focused_row(s, 1);
}

static void link_failure(fw89_screen *s, int error, unsigned mode) {
	struct bt_screen *bt = fw89_screen_data(s);
	bt->retry = mode;
	preferences(bt, -1);
	const char *peer = bt->name[0] ? bt->name : bt->peer;
	const char *hint = error == -ETIMEDOUT ? "settings.bt_check_range" :
	                   error == -EACCES ? "settings.bt_check_key" :
	                   error == -EBUSY ? "settings.bt_usb_internet" :
	                   error == -ECONNREFUSED || error == -ENOTSUP ? "settings.bt_check_mode" : NULL;
	struct fw89_dialog d = {
		.icon = FW89_ICON_WARNING,
		.title = mode == FW89_BT_PAIR_ONLY && error == -ETIMEDOUT ?
		         fw89_tr("settings.bt_pair_timeout") : link_title(error),
		.subject = error == -EBUSY ? peer : NULL,
		.text = hint ? fw89_tr(hint) : peer,
		.accept_label = fw89_tr("settings.bt_retry"), .dismiss_label = fw89_tr("settings.bt_close"),
		.answered = retry_link};
	fw89_dialog_show(s, &d);
}

static void bt_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct bt_screen *bt = fw89_screen_data(s);
	struct fw89_bluetooth_radio_status next = {0};
	struct fw89_bluetooth_details details;
	fw89_bluetooth_get_radio_status(&next);
	fw89_bluetooth_details(&details);
	if (bt->trial && next.state != FW89_BT_STARTING) {
		bool ok = fw89_bluetooth_speed(0) == (int)bt->trial;
		bt->trial = 0;
		if (ok)
			fw89_toast_show(fw89_tr("settings.bt_verified"), FW89_ICON_CHECK);
		else
			fw89_error_show(fw89_tr("settings.bt_rate_failed"));
		fw89_screen_rebuild(bt->detail ? bt->detail : s);
		if (bt->detail && bt->page == SPEED)
			fw89_list_set_focused_row(bt->detail, speed_focus(bt->baud));
	}
	bool failed = !bt->pairing && !bt->querying && next.link == FW89_BT_LINK_ERROR &&
	              bt->status.link != FW89_BT_LINK_ERROR;
	if (bt->status.link == FW89_BT_LISTENING && next.link == FW89_BT_DISCONNECTED &&
	    bt->details.seconds <= 1)
		fw89_error_show(fw89_tr("settings.bt_wait_timeout"));
	if (bt->pairing && !active(&next) && next.state == FW89_BT_READY) {
		bt->pairing = false;
		if (bt->detail)
			fw89_screen_pop(bt->detail);
		if (bt->detail) { /* an editor is open on it */
			if (next.link == FW89_BT_LINK_ERROR)
				fw89_error_show(link_why(next.link_error));
			else if (fw89_bluetooth_bond(bt->pairing_peer, false) == 1)
				fw89_toast_show(fw89_tr("settings.bt_paired_now"), FW89_ICON_CHECK);
			return;
		}
		memcpy(bt->peer, bt->pairing_peer, sizeof(bt->peer));
		fw89_screen_rebuild(s);
		fw89_list_set_focused_row(s, bt->selected > bt->count ? bt->count : bt->selected);
		if (next.link == FW89_BT_DISCONNECTED && fw89_bluetooth_bond(bt->peer, false) == 1) {
			if (audio_device(fw89_bluetooth_options(bt->peer, -1) >> 4) &&
			    !fw89_bluetooth_start(bt->peer, FW89_BT_HEADPHONES, NULL, 0)) {
				bt->adding = false;
				fw89_screen_rebuild(s);
				fw89_list_set_focused_row(s, 1);
			} else {
				char address[18];
				memcpy(address, bt->peer, sizeof(address));
				device_open(bt, address);
			}
			fw89_toast_show(fw89_tr("settings.bt_paired_now"), FW89_ICON_CHECK);
		} else if (next.link == FW89_BT_LINK_ERROR)
			link_failure(s, next.link_error, FW89_BT_PAIR_ONLY);
		return;
	}
	if (!bt_busy(next.state) && next.state != FW89_BT_READY) {
		fw89_timer_stop(bt->poll);
		bt->poll = 0;
	}
	if (bt->ssh_started && !next.ssh) {
		bt->ssh_started = false;
		if (fw89_bluetooth_ssh_control(FW89_SSH_FAILED, NULL) == 1)
			fw89_error_show(fw89_tr("settings.bt_ssh_error"));
	}
	if (next.link != FW89_BT_CONNECTED && bt->child)
		fw89_screen_pop(bt->child);
	else if (bt->child && next.ssh != bt->status.ssh) /* its last command has ended */
		fw89_screen_rebuild(bt->child);
	struct fw89_bluetooth_details before = bt->details;
	before.seconds = details.seconds;
	if (bt->waiting && !bt->detail && !memcmp(&bt->status, &next, sizeof(next)) &&
	    !memcmp(&before, &details, sizeof(details))) {
		char text[48];
		bt->details = details;
		fw89_element_set_text(s, bt->waiting, waiting_text(bt, text));
		return;
	}
	if (bt->querying && !active(&next)) {
		bt->querying = false;
		if (next.link == FW89_BT_LINK_ERROR)
			fw89_error_show(fw89_tr(next.link_error == -EACCES ? "settings.bt_rejected" :
			                   "settings.bt_no_profiles"));
		page(bt->detail, MODE_LIST);
	} else if (memcmp(&bt->status, &next, sizeof(next)) ||
	           memcmp(&bt->details, &details, sizeof(details)) ||
	           (bt->adding && next.state == FW89_BT_SCANNING && nearby_changed(bt))) {
		fw89_screen_rebuild(bt->detail ? bt->detail : s);
		if (failed) {
			if (!bt->detail && (details.mode < FW89_BT_PAIR_ONLY || details.mode == FW89_BT_SPEAKER) && next.peer[0]) {
				memcpy(bt->peer, next.peer, sizeof(bt->peer));
				link_failure(s, next.link_error, details.mode);
			} else
				fw89_error_show(link_why(next.link_error));
		}
	}
}

static void bt_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_data(s);
	enum fw89_bt_state state = bt->status.state;
	if (state == FW89_BT_STARTING || state == FW89_BT_STOPPING)
		return;
	int ret = 0;
	if (bt->adding && !active(&bt->status)) {
		if (!row) {
			if (state == FW89_BT_SCANNING)
				fw89_bluetooth_stop_search();
			else
				fw89_bluetooth_start_search();
			fw89_screen_rebuild(s);
			return;
		}
		if (row > bt->count || bt->pairing)
			return;
		struct fw89_bt_device *device = &bt->devices[row - 1];
		bt->selected = row;
		memcpy(bt->peer, device->address, sizeof(bt->peer));
		struct fw89_dialog d = {.icon = FW89_ICON_BLUETOOTH,
		        .title = fw89_tr("settings.bt_pair_question"),
		        .subject = device->name[0] ? device->name : NULL, .text = bt->peer,
		        .accept_label = fw89_tr("settings.bt_pair"), .dismiss_label = fw89_tr("ui.cancel"), .answered = retry_link};
		bt->retry = FW89_BT_PAIR_ONLY;
		fw89_dialog_show(s, &d);
		return;
	}
	if (row && row >= bt->local_row) {
		if (row == bt->local_row)
			device_open(bt, NULL);
		else if (row >= bt->local_row + 2 && row - bt->local_row - 2 < bt->saved_count)
			device_open(bt, bt->saved + 18 * (row - bt->local_row - 2));
		return;
	}
	row = row_id(bt, row);
	if (!row) {
		ret = fw89_bluetooth_set_enabled(state == FW89_BT_OFF || state == FW89_BT_ERROR);
	} else if (!active(&bt->status)) {
		if (row == 1) {
			ret = state == FW89_BT_SCANNING ? 0 : fw89_bluetooth_start_search();
			if (!ret) {
				bt->adding = true;
				fw89_screen_rebuild(s);
				fw89_list_set_focused_row(s, 0);
				return;
			}
		}
	} else if (row == 1) {
		ret = fw89_bluetooth_disconnect();
	} else if (row == 2 && bt->status.link == FW89_BT_CONNECTED && !bt->status.ip[0] &&
	           bt->mode == FW89_BT_GAMEPAD) {
		bt->child = fw89_screen_push(fw89_screen_app(s), &pad_def, bt);
		return;
	} else if (row == 5 && bt->status.ip[0] && bt->status.link == FW89_BT_CONNECTED) {
		if (fw89_store_has("ssh"))
			bt->child = fw89_screen_push(fw89_screen_app(s), &ssh_def, bt);
		else
			fw89_error_show(fw89_tr("settings.ssh_get"));
		return;
	} else if (bt->status.link == FW89_BT_CONNECTED && (row == 2 || (row == 3 && !bt->status.ip[0]))) {
		device_open(bt, bt->status.peer);
		return;
	} else {
		return;
	}
	if (ret < 0)
		fw89_error_show(failure(ret));
	fw89_screen_rebuild(s);
}

static void bt_destroy(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (bt->adding)
		fw89_bluetooth_stop_search();
	fw89_timer_stop(bt->poll);
	fw89_work_cancel(bt->ssh_stop);
	fw89_app_set_data(fw89_screen_app(s), NULL);
	free(bt);
}

static bool bt_key(fw89_screen *s, const struct fw89_key *key) {
	struct bt_screen *bt = fw89_screen_data(s);
	if (key->type != FW89_KEY_PRESS)
		return false;
	if (bt->adding && !active(&bt->status)) {
		if (key->role == FW89_KEY_ROLE_SOFT_RIGHT) {
			fw89_bluetooth_stop_search();
			bt->adding = false;
			fw89_screen_rebuild(s);
			fw89_list_set_focused_row(s, 1);
			return true;
		}
		if (key->role == FW89_KEY_ROLE_SOFT_LEFT) {
			bt_activate(s, 0);
			return true;
		}
	}
	if (bt->status.link != FW89_BT_LISTENING || key->role != FW89_KEY_ROLE_SOFT_RIGHT)
		return false;
	fw89_bluetooth_disconnect();
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_definition bt_def = {
        .id = "bluetooth", .build = bt_build, .key = bt_key, .row_chosen = bt_activate, .destroy = bt_destroy};

void bt_push(fw89_app *app) {
	struct bt_screen *bt = calloc(1, sizeof(*bt));
	if (!bt) {
		fw89_error_show(failure(-ENOMEM));
		return;
	}
	fw89_app_set_data(app, bt);
	bt->screen = fw89_screen_push(app, &bt_def, bt);
}

void bt_phone_push(fw89_app *app) {
	bt_push(app);
	struct bt_screen *bt = fw89_app_data(app);
	if (bt && (bt->status.state == FW89_BT_READY || bt->status.state == FW89_BT_SCANNING))
		device_open(bt, NULL);
}

void bt_pause(fw89_app *app) {
	struct bt_screen *bt = fw89_app_data(app);
	if (bt) {
		hide_password(bt);
		if (bt->held) {
			bt->held = 0;
			fw89_bluetooth_send_gamepad_state(0, 0, 0);
		}
		fw89_timer_stop(bt->poll);
		bt->poll = 0;
	}
}

/* Only the front screen is built again, which may not be the list that starts the poll. */
void bt_resume(fw89_app *app) {
	struct bt_screen *bt = fw89_app_data(app);
	if (bt && bt->screen && bt->poll <= 0)
		bt->poll = fw89_timer_start_repeating(app, 400, bt_poll, bt->screen);
}

void bt_open(fw89_app *app, const char *arg) {
	bool connect = !strncmp(arg, "bt+", 3);
	if ((!connect && strncmp(arg, "bt:", 3)) || strlen(arg) != 20 || fw89_bluetooth_bond(arg + 3, false) != 1)
		return;
	if (!fw89_app_data(app))
		bt_push(app);
	struct bt_screen *bt = fw89_app_data(app);
	if (!bt)
		return;
	device_open(bt, arg + 3);
	/* A peer can reconnect while the success screen is still visible.
	 * Never turn that Connect press into Disconnect. */
	if (connect && bt->detail && bt->actions[0] == CONNECT)
		device_activate(bt->detail, 0);
}
