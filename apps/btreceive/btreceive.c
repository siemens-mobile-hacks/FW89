/* SPDX-License-Identifier: MIT */
/*
 * The progress of the files that a Bluetooth device sends (doc/ui/README.md, "Receiving files").
 * ui/appmgr/bt_receive.c starts it, keeps it from being closed and ends it with the last file.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/bt_receive.h>

#define UPDATE_MS 300u

static struct fw89_receiving now;
static fw89_screen *screen;
static int timer;
static fw89_element name, bar, percent, bytes, files;

static unsigned done(void) {
	return now.got >= now.length ? 100 : (unsigned)((uint64_t)now.got * 100 / now.length);
}

static void percent_text(char *buf, size_t len) {
	if (now.length)
		snprintf(buf, len, "%u %%", done());
	else
		buf[0] = 0;
}

static void bytes_text(char *buf, size_t len) {
	char got[24], length[24];
	fw89_format_size(got, sizeof(got), now.got);
	fw89_format_size(length, sizeof(length), now.length);
	snprintf(buf, len, now.length ? "%s / %s" : "%s", got, length);
}

static void files_text(char *buf, size_t len) {
	if (now.files)
		fw89_trn("ui.bt_files_so_far", (long)now.files, buf, len);
	else
		buf[0] = 0;
}

static void update(void *ctx) {
	char buf[64];
	(void)ctx;
	fw89_receiving_get(&now);
	fw89_element_set_text(screen, name, now.name);
	fw89_element_set_hidden(screen, bar, !now.length);
	fw89_element_set_progress(screen, bar, now.length ? done() : 0);
	percent_text(buf, sizeof(buf));
	fw89_element_set_text(screen, percent, buf);
	fw89_element_set_hidden(screen, percent, !now.length);
	bytes_text(buf, sizeof(buf));
	fw89_element_set_text(screen, bytes, buf);
	files_text(buf, sizeof(buf));
	fw89_element_set_text(screen, files, buf);
}

static void build(fw89_screen *s) {
	char buf[64];
	bool square = fw89_display_is_square();
	fw89_receiving_get(&now);
	fw89_screen_set_title(s, fw89_tr("ui.bt_receiving"));
	fw89_screen_set_panel(s, FW89_GAP_M);
	fw89_element box = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, FW89_ELEMENT_FILL | FW89_ELEMENT_GROW | FW89_ELEMENT_ALIGN_CENTER,
	        square ? FW89_GAP_XS : FW89_GAP_S);
	fw89_panel_add_icon(s, box, 0, FW89_ICON_BLUETOOTH, square ? FW89_ICON_SIZE_MENU : FW89_ICON_SIZE_LARGE,
	        FW89_COLOR_ACCENT);
	name = fw89_panel_add_text(s, box, FW89_ELEMENT_SCROLLS | FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_BODY_STRONG, FW89_COLOR_TEXT, now.name);
	bar = fw89_panel_add_progress_bar(s, box, FW89_ELEMENT_FILL | (now.length ? 0 : FW89_ELEMENT_HIDDEN), 0,
	        now.length ? done() : 0, 100);
	percent_text(buf, sizeof(buf));
	percent = fw89_panel_add_text(s, box, FW89_ELEMENT_ALIGN_CENTER | (now.length ? 0 : FW89_ELEMENT_HIDDEN), FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT, buf);
	bytes_text(buf, sizeof(buf));
	bytes = fw89_panel_add_text(s, box, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, buf);
	files_text(buf, sizeof(buf));
	files = fw89_panel_add_text(s, box, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, buf);
	fw89_screen_set_softkeys(s, fw89_tr("ui.hide"), FW89_ICON_NONE, fw89_tr("ui.cancel"));
	/* Started hidden, the app has nothing to update until it is looked at. */
	if (timer <= 0)
		timer = fw89_timer_start_repeating(fw89_screen_app(s), UPDATE_MS, update, NULL);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT)
		fw89_screen_pop(s);
	else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT)
		fw89_receiving_cancel();
	else
		return false;
	return true;
}

static const char *where(fw89_screen *s) {
	static char text[200];
	char part[64];
	(void)s;
	fw89_receiving_get(&now);
	if (now.length)
		percent_text(part, sizeof(part));
	else
		bytes_text(part, sizeof(part));
	snprintf(text, sizeof(text), "%s · %s", part, now.name);
	return text;
}

static const struct fw89_screen_definition def = {
        .id = "btreceive", .build = build, .key = key, .switcher_subtitle = where};

static void paused(fw89_app *app) {
	(void)app;
	fw89_timer_stop(timer);
	timer = 0;
}

static int create(fw89_app *app) {
	screen = fw89_screen_push(app, &def, NULL);
	return screen ? 0 : -ENOMEM;
}

const struct fw89_app_definition fw89_app_btreceive = {
        .id = "btreceive",
        .name = "ui.bt_receiving",
        .icon = FW89_ICON_BLUETOOTH,
        .create = create,
        .pause = paused,
        .destroy = paused,
        .hidden_in_menu = true,
};
