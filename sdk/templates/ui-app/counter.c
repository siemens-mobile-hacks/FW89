/* SPDX-License-Identifier: MIT */
/*
 * A UI app (sdk/guide.md, sdk/README.md): a number that the centre key counts up. Opened from
 * Files it runs at once; installed, it is in the Apps menu.
 */
#include <stdio.h>

#include <fw89/fw89.h>
#include <fw89/package.h>

static unsigned count;
static fw89_el label;

static void main_build(fw89_screen *s) {
	char buf[32];
	fw89_title(s, "Counter");
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	snprintf(buf, sizeof(buf), "%u", count);
	label = fw89_el_text(s, root, FW89_EL_CENTER, FW89_TEXT_HEADLINE, FW89_C_ACCENT, buf);
	fw89_softkeys(s, NULL, FW89_ICON_HASH, fw89_tr("ui.back"));
}

static bool main_key(fw89_screen *s, const struct fw89_key *k) {
	char buf[32];
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_CENTER)
		return false;
	snprintf(buf, sizeof(buf), "%u", ++count);
	fw89_el_set_text(s, label, buf);
	return true;
}

static const struct fw89_screen_def main_def = {.id = "main", .build = main_build, .key = main_key};

static int counter_create(fw89_app *app) {
	return fw89_screen_push(app, &main_def, NULL) ? 0 : -1;
}

const struct fw89_app_def counter_app = {
        .id = "counter", .name = "Counter", .icon = FW89_ICON_HASH, .create = counter_create};

FW89_UI_APP("counter", "1.0", counter_app);
FW89_TITLE("Counter");
FW89_TITLE_IN("ru", "Счётчик");
