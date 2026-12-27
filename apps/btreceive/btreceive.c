/* SPDX-License-Identifier: MIT */
/*
 * The progress of the files that a Bluetooth device sends (doc/ui/README.md, "Receiving files").
 * ui/appmgr/bt_receive.c starts it, keeps it from being closed and ends it with the last file.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/bt_receive.h>

#define UPDATE_MS 300u

static struct fw89_receiving now;
static fw89_screen *screen;
static fw89_timer *timer;
static fw89_el name, bar, percent, bytes, files;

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
	fw89_el_set_text(screen, name, now.name);
	fw89_el_set_hidden(screen, bar, !now.length);
	fw89_el_set_value(screen, bar, now.length ? done() : 0);
	percent_text(buf, sizeof(buf));
	fw89_el_set_text(screen, percent, buf);
	fw89_el_set_hidden(screen, percent, !now.length);
	bytes_text(buf, sizeof(buf));
	fw89_el_set_text(screen, bytes, buf);
	files_text(buf, sizeof(buf));
	fw89_el_set_text(screen, files, buf);
}

static void build(fw89_screen *s) {
	char buf[64];
	bool square = fw89_ui_square();
	fw89_receiving_get(&now);
	fw89_title(s, fw89_tr("ui.bt_receiving"));
	fw89_panel(s, FW89_GAP_M);
	fw89_el box = fw89_el_box(s, FW89_EL_ROOT, FW89_EL_FILL | FW89_EL_GROW | FW89_EL_CENTER,
	        square ? FW89_GAP_XS : FW89_GAP_S);
	fw89_el_icon(s, box, 0, FW89_ICON_BLUETOOTH, square ? FW89_ICONSIZE_MENU : FW89_ICONSIZE_HERO,
	        FW89_C_ACCENT);
	name = fw89_el_text(s, box, FW89_EL_DATA | FW89_EL_CENTER, FW89_TEXT_BODY_STRONG, FW89_C_TEXT, now.name);
	bar = fw89_el_bar(s, box, FW89_EL_FILL | (now.length ? 0 : FW89_EL_HIDDEN), 0,
	        now.length ? done() : 0, 100);
	percent_text(buf, sizeof(buf));
	percent = fw89_el_text(s, box, FW89_EL_CENTER | (now.length ? 0 : FW89_EL_HIDDEN), FW89_TEXT_CAPTION,
	        FW89_C_TEXT, buf);
	bytes_text(buf, sizeof(buf));
	bytes = fw89_el_text(s, box, FW89_EL_CENTER, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	files_text(buf, sizeof(buf));
	files = fw89_el_text(s, box, FW89_EL_CENTER, FW89_TEXT_CAPTION, FW89_C_TEXT2, buf);
	fw89_softkeys(s, fw89_tr("ui.hide"), FW89_ICON_NONE, fw89_tr("ui.cancel"));
	/* Started hidden, the app has nothing to update until it is looked at. */
	if (!timer)
		timer = fw89_timer_start(fw89_screen_app(s), UPDATE_MS, true, update, NULL);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_SOFT_LEFT)
		fw89_screen_pop(s);
	else if (k->role == FW89_ROLE_SOFT_RIGHT)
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

static const struct fw89_screen_def def = {
        .id = "btreceive", .build = build, .key = key, .where = where};

static void paused(fw89_app *app) {
	(void)app;
	fw89_timer_stop(timer);
	timer = NULL;
}

static int create(fw89_app *app) {
	screen = fw89_screen_push(app, &def, NULL);
	return screen ? 0 : -ENOMEM;
}

const struct fw89_app_def fw89_app_btreceive = {
        .id = "btreceive",
        .name = "ui.bt_receiving",
        .icon = FW89_ICON_BLUETOOTH,
        .create = create,
        .pause = paused,
        .destroy = paused,
        .menu_hidden = true,
};
