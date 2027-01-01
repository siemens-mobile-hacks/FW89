/* SPDX-License-Identifier: MIT */
/* Authorization and PIN entry belong to the system, not the requesting app. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth/service.h>
#include "ui/core.h"
#include "ui/port.h"

static struct {
	unsigned id, mode, used;
	bool generated, pin_entry, paired;
	char peer[64], pin[17];
} prompt;

static char completed[18], completed_name[64];

static const char *const modes[] = {
	"ui.bt_receive", "settings.bt_allow_read", "settings.bt_allow_write", "settings.bt_local_name",
	"settings.bt_reverse_name", "settings.bt_pad", "settings.bt_audio_name", "settings.bt_speaker_name"
};

/* The bluetooth_answer mode of entry I of modes[]. */
static unsigned allowed(unsigned i) {
	return i == BT_AUDIO + 1 ? BT_SPEAKER : i ? BT_BROWSE + i - 1 : BT_RECEIVE;
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, ui_tr(prompt.pin_entry ? "settings.bt_pin" : "ui.bt_request"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_S);
	fw89_panel_add_text(s, root, FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY_STRONG, FW89_COLOR_TEXT, prompt.peer);
	if (prompt.pin_entry) {
		fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY,
		             ui_tr(prompt.generated ? "settings.bt_generated" : "settings.bt_code"));
		fw89_element field = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL | FW89_ELEMENT_INPUT_FIELD, FW89_GAP_0);
		if (prompt.used)
			fw89_panel_add_text(s, field, 0, FW89_TEXT_BODY_STRONG, FW89_COLOR_TEXT, prompt.pin);
		fw89_panel_add_text(s, field, 0, FW89_TEXT_BODY, FW89_COLOR_ACCENT, "|");
		if (!prompt.used)
			fw89_panel_add_text(s, field, 0, FW89_TEXT_BODY, FW89_COLOR_TEXT_SECONDARY, ui_tr("settings.bt_digits"));
		fw89_screen_set_softkeys(s, ui_tr(prompt.used ? "ui.clear" : "ui.bt_generate"),
		                 prompt.used ? FW89_ICON_CHECK : FW89_ICON_NONE, ui_tr("ui.cancel"));
	} else if (!prompt.paired) {
		fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP, FW89_TEXT_BODY, FW89_COLOR_TEXT, ui_tr("settings.bt_pair_question"));
		fw89_screen_set_softkeys(s, ui_tr("settings.bt_pair"), FW89_ICON_CHECK, ui_tr("ui.call_reject"));
	} else {
		fw89_panel_add_text(s, root, FW89_ELEMENT_WRAP, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, ui_tr("ui.bt_choose"));
		fw89_element row = fw89_panel_add_box(s, root, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
		fw89_panel_add_icon(s, row, 0, FW89_ICON_CARET_LEFT, FW89_ICON_SIZE_INLINE, FW89_COLOR_ACCENT);
		fw89_panel_add_text(s, row, FW89_ELEMENT_GROW | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_WRAP, FW89_TEXT_BODY,
		             FW89_COLOR_TEXT, ui_tr(modes[prompt.mode]));
		fw89_panel_add_icon(s, row, 0, FW89_ICON_CARET_RIGHT, FW89_ICON_SIZE_INLINE, FW89_COLOR_ACCENT);
		fw89_screen_set_softkeys(s, ui_tr("ui.bt_accept"), FW89_ICON_CHECK, ui_tr("ui.call_reject"));
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return true;
	int digit = fw89_key_digit(k);
	if (prompt.paired && !prompt.pin_entry && (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT ||
	                          k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		unsigned count = sizeof(modes) / sizeof(*modes);
		bool forward = k->role == FW89_KEY_ROLE_RIGHT || k->role == FW89_KEY_ROLE_DOWN;
		prompt.mode = (prompt.mode + (forward ? 1 : count - 1)) % count;
	} else if (digit >= 0 && prompt.pin_entry) {
		prompt.generated = false;
		if (prompt.used < sizeof(prompt.pin) - 1)
			prompt.pin[prompt.used++] = '0' + digit;
	} else if (k->role == FW89_KEY_ROLE_SOFT_LEFT && prompt.pin_entry) {
		prompt.generated = false;
		if (prompt.used)
			prompt.pin[--prompt.used] = 0;
		else if (!bluetooth_generate_pin(prompt.pin)) {
			prompt.used = 6;
			prompt.generated = true;
		} else
			ui_error_show(ui_tr("settings.bt_pin_error"));
	} else {
		bool accept = k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT;
		if (!accept && k->role != FW89_KEY_ROLE_SOFT_RIGHT && k->role != FW89_KEY_ROLE_END)
			return true;
		if (accept && prompt.pin_entry && !prompt.used)
			return true;
		unsigned mode = prompt.paired && !prompt.pin_entry ? allowed(prompt.mode) : BT_PAIR_ONLY;
		int rc = bluetooth_answer(prompt.id, mode, accept ? prompt.pin : NULL);
		if (rc && rc != -ENOENT)
			ui_error_show(ui_tr(rc == -ENOSPC ? "settings.bt_full" : "settings.bt_invalid"));
		ui_bt_tick();
		return true;
	}
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_definition def = {.id = "bt-incoming", .build = build, .key = key};
static fw89_screen screen = {.def = &def, .sk_icon = FW89_ICON_NONE};

static void success_build(fw89_screen *s) {
	fw89_screen_set_title(s, ui_tr("settings.bt_success"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_S);
	fw89_panel_add_text(s, root, FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY_STRONG, FW89_COLOR_TEXT,
	             completed_name[0] ? completed_name : completed);
	fw89_screen_set_softkeys(s, ui_tr(UI_SCREEN_W < 176 ? "settings.bt_connect_short" : "settings.bt_connect"),
	              FW89_ICON_CHECK, ui_tr("settings.bt_close"));
}

static bool success_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if (k->type != FW89_KEY_PRESS)
		return true;
	bool open = k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT;
	if (!open && k->role != FW89_KEY_ROLE_SOFT_RIGHT && k->role != FW89_KEY_ROLE_END)
		return true;
	char arg[21] = "bt:";
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT)
		arg[2] = '+';
	memcpy(arg + 3, completed, sizeof(completed));
	completed[0] = 0;
	ui_show_front();
	if (open)
		fw89_app_start("settings", arg);
	return true;
}

static const struct fw89_screen_definition success_def = {
	.id = "bt-paired", .build = success_build, .key = success_key};
static fw89_screen success = {.def = &success_def, .sk_icon = FW89_ICON_NONE};

fw89_screen *ui_bt_screen(void) {
	return prompt.id ? &screen : completed[0] ? &success : NULL;
}

void ui_bt_start(void) {
	bluetooth_set_listener(ui_port_wake);
}

uint32_t ui_bt_tick(void) {
	uint32_t next = ui_receive_tick();
	char peer[18];
	bool paired, enabled;
	unsigned id = bluetooth_offer(peer, &paired, &enabled);
	bool change = false;
	if (id || !enabled) {
		change = completed[0] != 0;
		completed[0] = 0;
	} else if (bluetooth_paired_event(completed)) {
		completed_name[0] = 0;
		bluetooth_preferences(completed, -1, NULL, NULL, NULL, completed_name, sizeof(completed_name));
		change = true;
	}
	if (prompt.id != id || change) {
		memset(&prompt, 0, sizeof(prompt));
		if (id) {
			struct bluetooth_details details;
			bluetooth_details(&details);
			prompt.id = id;
			prompt.paired = paired;
			prompt.pin_entry = bluetooth_needs_pin(id);
			if (details.name[0])
				memcpy(prompt.peer, details.name, sizeof(prompt.peer));
			else
				memcpy(prompt.peer, peer, sizeof(peer));
			ui_power_lit();
		}
		if (id && ui_front() == &screen && screen.obj)
			fw89_screen_rebuild(&screen);
		else
			ui_show_front();
	}
	/* The service wakes the UI for what comes, not when the peer takes its request back. */
	return prompt.id ? ui_tick_min(next, 300) : next;
}
