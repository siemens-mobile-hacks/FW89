/* SPDX-License-Identifier: MIT */
/*
 * A UI app (sdk/guide.md, sdk/README.md): a number that the centre key counts up. Opened from
 * Files it runs at once; installed, it is in the Apps menu.
 */
#include <stdio.h>

#include <fw89/fw89.h>
#include <fw89/package.h>

static unsigned count;
static fw89_element label;

static void main_build(fw89_screen *s) {
	char buf[32];
	fw89_screen_set_title(s, "Counter");
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
	snprintf(buf, sizeof(buf), "%u", count);
	label = fw89_panel_add_text(s, root, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_HEADLINE, FW89_COLOR_ACCENT, buf);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_HASH, fw89_app_translate(fw89_screen_app(s), "ui.back"));
}

static bool main_key(fw89_screen *s, const struct fw89_key *k) {
	char buf[32];
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_CENTER)
		return false;
	snprintf(buf, sizeof(buf), "%u", ++count);
	fw89_element_set_text(s, label, buf);
	return true;
}

static const struct fw89_screen_definition main_def = {.id = "main", .build = main_build, .key = main_key};

static int counter_create(fw89_app *app) {
	return fw89_screen_push(app, &main_def, NULL) ? 0 : -1;
}

const struct fw89_app_definition counter_app = {
        .id = FW89_APP_NAME, .name = FW89_APP_TITLE, .icon = FW89_ICON_HASH, .create = counter_create};

FW89_APP(FW89_APP_NAME, FW89_APP_VERSION, counter_app);
FW89_TITLE(FW89_APP_TITLE);
