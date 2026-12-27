/* SPDX-License-Identifier: MIT */
/*
 * Targets (fw89/system/target.h; doc/ui/README.md, "Targets"): what they are called, whether they
 * are there, and opening them; the pages of Settings, the main menu's places and the idle screen's
 * softkeys.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fw89/bluetooth.h>
#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/program.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>

#include "ui/core.h"
#include "../sdk/menu_store.h"

/* --- The pages of Settings -------------------------------------------------------------------- */

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define CABLE_IMAGE 1 /* the S66's: apps/settings has fewer pages there */
#else
#define CABLE_IMAGE 0
#endif

enum { ALWAYS, INSTALLED, BLUETOOTH, LEGACY };

static const struct {
	struct fw89_settings_page page;
	uint8_t needs;
} pages[] = {
        {{"bluetooth", "settings.bluetooth", FW89_ICON_BLUETOOTH, NULL, NULL}, BLUETOOTH},
        {{"bluetooth/phone", "settings.bt_my", FW89_ICON_DEVICE_MOBILE, NULL, NULL}, BLUETOOTH},
        {{"appearance", "settings.appearance", FW89_ICON_IMAGES, NULL, NULL}, ALWAYS},
        {{"appearance/theme", "theme.title", FW89_ICON_IMAGES, NULL, NULL}, ALWAYS},
        {{"appearance/icons", "icons.title", FW89_ICON_SQUARES_FOUR, NULL, NULL}, ALWAYS},
        {{"appearance/icons/apps", "icons.apps", FW89_ICON_SQUARES_FOUR, NULL, NULL}, ALWAYS},
        {{"appearance/icons/system", "icons.system", FW89_ICON_SQUARES_FOUR, NULL, NULL}, ALWAYS},
        {{"appearance/icons/status", "icons.status", FW89_ICON_SQUARES_FOUR, NULL, NULL}, ALWAYS},
        {{"appearance/fonts", "fonts.title", FW89_ICON_FILE_TEXT, NULL, NULL}, ALWAYS},
        {{"appearance/status-bar", "settings.status_bar", FW89_ICON_BATTERY_FULL, NULL, NULL}, ALWAYS},
        {{"appearance/widgets", "extras.widget", FW89_ICON_CLOCK, NULL, NULL}, ALWAYS},
        {{"appearance/switcher", "settings.task_switcher", FW89_ICON_CARDS, NULL, NULL}, ALWAYS},
        {{"display", "settings.display", FW89_ICON_SUN, NULL, NULL}, INSTALLED},
        {{"display/backlight", "settings.backlight", FW89_ICON_TIMER, NULL, NULL}, INSTALLED},
        {{"sound", "settings.sound", FW89_ICON_SPEAKER_HIGH, NULL, NULL}, INSTALLED},
        {{"sound/profile", "sound.profile", FW89_ICON_BELL, NULL, NULL}, INSTALLED},
        {{"sound/profile/normal", "sound.normal", FW89_ICON_BELL, NULL, NULL}, INSTALLED},
        {{"sound/profile/meeting", "sound.meeting", FW89_ICON_BELL, NULL, NULL}, INSTALLED},
        {{"sound/profile/outdoors", "sound.outdoors", FW89_ICON_BELL, NULL, NULL}, INSTALLED},
        {{"sound/profile/silent", "sound.silent", FW89_ICON_BELL_SLASH, NULL, NULL}, INSTALLED},
        {{"sound/call", "sound.tone_call", FW89_ICON_MUSIC_NOTES, NULL, NULL}, INSTALLED},
        {{"sound/message", "sound.tone_message", FW89_ICON_MUSIC_NOTES, NULL, NULL}, INSTALLED},
        {{"sound/equalizer", "settings.equalizer", FW89_ICON_EQUALIZER, NULL, NULL}, INSTALLED},
        {{"apps", "settings.apps", FW89_ICON_SQUARES_FOUR, "apps", "manage"}, INSTALLED},
        {{"storage", "settings.storage", FW89_ICON_FOLDER_SIMPLE, NULL, NULL}, ALWAYS},
        {{"storage/screenshots", "settings.shots", FW89_ICON_FOLDER_SIMPLE, NULL, NULL}, ALWAYS},
        {{"keyboard", "settings.keyboard", FW89_ICON_KEYBOARD, NULL, NULL}, ALWAYS},
        {{"keyboard/lock", "settings.keypad_lock", FW89_ICON_LOCK_SIMPLE, NULL, NULL}, INSTALLED},
        {{"keyboard/shortcuts", "shortcuts.name", FW89_ICON_KEYBOARD, "shortcuts", NULL}, ALWAYS},
#if UI_HAS_GSM
        {{"keyboard/shortcuts/speed", "speeddial.name", FW89_ICON_DEVICE_MOBILE, "shortcuts", "speed"}, ALWAYS},
#endif
        {{"keyboard/shortcuts/idle", "ui.idle_screen", FW89_ICON_CLOCK, "shortcuts", "idle"}, ALWAYS},
        {{"keyboard/shortcuts/menu", "mainmenu.name", FW89_ICON_LIST, "shortcuts", "menu"}, ALWAYS},
        {{"keyboard/keys", "keys.name", FW89_ICON_KEY_PRESS, NULL, NULL}, ALWAYS},
        {{"processor", "settings.processor", FW89_ICON_LIGHTNING, NULL, NULL}, ALWAYS},
        {{"time", "settings.date_time", FW89_ICON_CLOCK, NULL, NULL}, ALWAYS},
        {{"time/date", "settings.date", FW89_ICON_CALENDAR_BLANK, NULL, NULL}, ALWAYS},
        {{"time/time", "settings.time", FW89_ICON_CLOCK, NULL, NULL}, ALWAYS},
        {{"time/zone", "settings.time_zone", FW89_ICON_GLOBE, NULL, NULL}, ALWAYS},
        {{"language", "settings.language", FW89_ICON_GLOBE, NULL, NULL}, ALWAYS},
        {{"language/dictionary", "t9.dictionary", FW89_ICON_BOOK_OPEN, NULL, NULL}, INSTALLED},
#if UI_HAS_GSM
        {{"phone", "phone.name", FW89_ICON_SIM_CARD, NULL, NULL}, ALWAYS},
        {{"phone/network", "phone.network", FW89_ICON_SIM_CARD, NULL, NULL}, ALWAYS},
        {{"phone/access", "phone.access_point", FW89_ICON_SIM_CARD, NULL, NULL}, ALWAYS},
        {{"phone/codes", "phone.codes", FW89_ICON_SIM_CARD, NULL, NULL}, ALWAYS},
        {{"phone/fixed", "phone.fixed", FW89_ICON_SIM_CARD, NULL, NULL}, ALWAYS},
#endif
        {{"about", "settings.about", FW89_ICON_INFO, "about", NULL}, LEGACY},
        {{"about/battery", "history.name", FW89_ICON_BATTERY_FULL, "about", "battery"}, LEGACY},
        {{"about/battery/statistics", "history.stats", FW89_ICON_BATTERY_FULL, "about", "statistics"}, LEGACY},
        {{"about/licenses", "settings.licenses", FW89_ICON_FILE_TEXT, "about", "licenses"}, LEGACY},
};
#define N_PAGES (sizeof(pages) / sizeof(pages[0]))

static bool page_here(unsigned i) {
	if (pages[i].needs != ALWAYS && pages[i].needs != LEGACY && CABLE_IMAGE)
		return false;
	return pages[i].needs != BLUETOOTH || (!UI_SHELL_ONLY && fw89_bluetooth_supported());
}

const struct fw89_settings_page *fw89_settings_page_at(unsigned index) {
	for (unsigned i = 0; i < N_PAGES; i++)
		if (pages[i].needs != LEGACY && page_here(i) && index-- == 0)
			return &pages[i].page;
	return NULL;
}

static const struct fw89_settings_page *page_of(const char *id, size_t len) {
	for (unsigned i = 0; i < N_PAGES; i++)
		if (strlen(pages[i].page.id) == len && !memcmp(pages[i].page.id, id, len) && page_here(i))
			return &pages[i].page;
	return NULL;
}

/* What became a page of another app or moved in Settings: its old name is in the users' files. */
static const struct {
	const char *was, *now;
} moved[] = {
        {FW89_TARGET_PAGE "display/appearance", FW89_TARGET_PAGE "appearance"},
        {FW89_TARGET_PAGE "display/appearance/theme", FW89_TARGET_PAGE "appearance/theme"},
        {FW89_TARGET_PAGE "display/appearance/icons", FW89_TARGET_PAGE "appearance/icons"},
        {FW89_TARGET_PAGE "display/appearance/icons/apps", FW89_TARGET_PAGE "appearance/icons/apps"},
        {FW89_TARGET_PAGE "display/appearance/icons/system", FW89_TARGET_PAGE "appearance/icons/system"},
        {FW89_TARGET_PAGE "display/appearance/icons/status", FW89_TARGET_PAGE "appearance/icons/status"},
        {FW89_TARGET_PAGE "display/appearance/fonts", FW89_TARGET_PAGE "appearance/fonts"},
        {FW89_TARGET_PAGE "display/status-bar", FW89_TARGET_PAGE "appearance/status-bar"},
        {FW89_TARGET_PAGE "display/widgets", FW89_TARGET_PAGE "appearance/widgets"},
        {FW89_TARGET_PAGE "switcher", FW89_TARGET_PAGE "appearance/switcher"},
        {FW89_TARGET_PAGE "lock", FW89_TARGET_PAGE "keyboard/lock"},
        {FW89_TARGET_PAGE "shortcuts", FW89_TARGET_PAGE "keyboard/shortcuts"},
        {FW89_TARGET_PAGE "shortcuts/speed", FW89_TARGET_PAGE "keyboard/shortcuts/speed"},
        {FW89_TARGET_PAGE "shortcuts/idle", FW89_TARGET_PAGE "keyboard/shortcuts/idle"},
        {FW89_TARGET_PAGE "shortcuts/menu", FW89_TARGET_PAGE "keyboard/shortcuts/menu"},
        {FW89_TARGET_PAGE "keys", FW89_TARGET_PAGE "keyboard/keys"},
        {FW89_TARGET_PAGE "display/switcher", FW89_TARGET_PAGE "appearance/switcher"},
        {FW89_TARGET_PAGE "display/theme", FW89_TARGET_PAGE "appearance/theme"},
        {FW89_TARGET_PAGE "display/icons", FW89_TARGET_PAGE "appearance/icons"},
        {FW89_TARGET_PAGE "display/fonts", FW89_TARGET_PAGE "appearance/fonts"},
        {FW89_TARGET_PAGE "display/icons/apps", FW89_TARGET_PAGE "appearance/icons/apps"},
        {FW89_TARGET_PAGE "display/icons/system", FW89_TARGET_PAGE "appearance/icons/system"},
        {FW89_TARGET_PAGE "display/icons/status", FW89_TARGET_PAGE "appearance/icons/status"},
        {FW89_TARGET_APP "speeddial", FW89_TARGET_PAGE "keyboard/shortcuts/speed"},
        {FW89_TARGET_APP "mainmenu", FW89_TARGET_PAGE "keyboard/shortcuts/menu"},
        {FW89_TARGET_PAGE "display/menu", FW89_TARGET_PAGE "keyboard/shortcuts/menu"},
};

static const char *id_now(const char *id) {
	for (unsigned i = 0; i < sizeof(moved) / sizeof(moved[0]); i++)
		if (!strcmp(moved[i].was, id))
			return moved[i].now;
	return id;
}

const struct fw89_settings_page *ui_moved_app(const char *id) {
	char was[32];
	snprintf(was, sizeof(was), FW89_TARGET_APP "%s", id);
	const char *now = id_now(was);
	const char *page = now == was ? NULL : fw89_target_is(now, FW89_TARGET_PAGE);
	return page ? page_of(page, strlen(page)) : NULL;
}

void fw89_settings_page_where(const char *id, char *buf, size_t len) {
	size_t used = 0;
	buf[0] = 0;
	for (const char *end = strchr(id, '/'); end && used < len; end = strchr(end + 1, '/')) {
		const struct fw89_settings_page *p = page_of(id, (size_t)(end - id));
		if (p)
			used += (size_t)snprintf(
			        buf + used, len - used, "%s%s", used ? " · " : "", ui_tr(p->name));
	}
	if (!used)
		snprintf(buf, len, "%s", ui_tr("settings.name"));
}

/* --- Looking one up --------------------------------------------------------------------------- */

/* snprintf's formatting costs more than the copy, and the menu does a dozen each time it opens. */
static void copy(char *out, size_t len, const char *s) {
	size_t n = strnlen(s, len - 1);
	memcpy(out, s, n);
	out[n] = 0;
}

const char *fw89_app_menu_name(const struct fw89_app_def *def) {
	return ui_tr(!strcmp(def->id, "phonemenu") ? "ui.phone_menu"
	             : !strcmp(def->id, "music") ? "ui.mediaplayer"
	             : !strcmp(def->id, "files") ? "ui.explorer"
	                                         : def->name);
}

static void look_app(const char *id, struct fw89_target_look *out) {
	const struct fw89_app_def *def = ui_image_app(id);
	out->app = id;
	if (def) {
		copy(out->name, sizeof(out->name), fw89_app_menu_name(def));
		out->icon = def->icon;
		out->missing = def->create == ui_package_create && !fw89_store_has(id);
		return;
	}
	struct fw89_store_item it;
	int i = fw89_store_find(id);
	out->icon = FW89_ICON_SQUARES_FOUR;
	out->data = true;
	if (i >= 0 && !fw89_store_item(i, &it) && it.kind == FW89_MODULE_UI) {
		snprintf(out->name, sizeof(out->name), "%s", it.title ? it.title : it.name);
		if (it.icon != FW89_ICON_NONE)
			out->icon = it.icon;
	} else {
		out->missing = !fw89_store_running();
	}
}

void fw89_target_look(const struct fw89_target *t, struct fw89_target_look *out) {
	const char *s, *id = id_now(t->id);
	memset(out, 0, sizeof(*out));
	out->icon = FW89_ICON_NONE;
	if (fw89_target_is(id, "folder:")) {
		out->icon = FW89_ICON_FOLDER_SIMPLE;
		out->data = true;
	} else if ((s = fw89_target_is(id, FW89_TARGET_NUMBER))) {
		bool known =
		        !UI_SHELL_ONLY && fw89_contact_find(s, out->name, sizeof(out->name), NULL) == 1;
		if (!known)
			snprintf(out->name, sizeof(out->name), "%s", s);
		out->icon = known ? FW89_ICON_USER : FW89_ICON_DEVICE_MOBILE;
		out->data = true;
	} else if ((s = fw89_target_is(id, FW89_TARGET_APP))) {
		look_app(s, out);
	} else if ((s = fw89_target_is(id, FW89_TARGET_JAVA))) {
		out->app = t->id;
		out->icon = FW89_ICON_COFFEE;
		out->data = true;
		out->missing = access(s, F_OK) != 0;
	} else if ((s = fw89_target_is(id, FW89_TARGET_PAGE))) {
		out->app = fw89_target_is(t->id, FW89_TARGET_APP); /* an icon pack's picture of what moved */
		const struct fw89_settings_page *p = page_of(s, strlen(s));
		out->icon = p ? p->icon : FW89_ICON_GEAR_SIX;
		out->missing = !p;
		if (p)
			snprintf(out->name, sizeof(out->name), "%s", ui_tr(p->name));
	} else {
		out->missing = t->id[0] != 0; /* a kind of a later version */
	}
	if (!out->name[0])
		snprintf(out->name, sizeof(out->name), "%.*s", (int)sizeof(out->name) - 1,
		        t->name[0] ? t->name : t->id);
}

bool fw89_target_app_at(unsigned index, struct fw89_target *out) {
	const struct fw89_app_def *def;
	struct fw89_store_item it;
	const char *id = NULL;
	for (unsigned i = 0; !id && (def = ui_image_app_at(i)); i++) {
		bool there = def->create != ui_package_create || fw89_store_has(def->id);
		bool listed = !def->menu_hidden || !strcmp(def->id, "about") || !strcmp(def->id, "phonemenu");
		if (listed && there && index-- == 0)
			id = def->id;
	}
	for (int i = 0; !id && !fw89_store_item(i, &it); i++)
		if (it.kind == FW89_MODULE_UI && !it.hidden && !ui_image_app(it.name) && index-- == 0)
			id = it.name;
	if (!id)
		return false;
	memset(out, 0, sizeof(*out));
	snprintf(out->id, sizeof(out->id), FW89_TARGET_APP "%s", id);
	return true;
}

/* --- Opening one ------------------------------------------------------------------------------ */

static int gone(const struct fw89_target *t, const char *key) {
	struct fw89_target_look look;
	char text[256];
	const char *msg = ui_tr(key), *at = strstr(msg, "{name}");
	fw89_target_look(t, &look);
	snprintf(text, sizeof(text), "%.*s%s%s", at ? (int)(at - msg) : 0, msg, at ? look.name : "",
	        at ? at + 6 : msg);
	ui_error_show(text);
	return -ENOENT;
}

static int open_app(const struct fw89_target *t, const char *id) {
	char path[64], why[160];
	if (ui_image_app(id))
		return ui_app_launch(id, NULL, false); /* it says itself why it can't */
	if (fw89_store_running()) {
		ui_error_show(ui_tr("store.busy"));
		return -EBUSY;
	}
	if (fw89_store_find(id) < 0)
		return gone(t, "ui.not_installed");
	snprintf(path, sizeof(path), "/app/bin/%s", id);
	int err = ui_file_launch(path, why, sizeof(why));
	if (err < 0)
		ui_error_show(why);
	return err;
}

static int open_java(const struct fw89_target *t, const char *path) {
	struct fw89_status st;
	if (access(path, F_OK)) {
		fw89_status_get(&st);
		bool card = !strncmp(path, FW89_DIR_CARD "/", sizeof(FW89_DIR_CARD));
		return gone(t, card && st.card != FW89_CARD_MOUNTED ? "target.card_out" : "target.deleted");
	}
	if (!ui_image_app("j2me")) {
		ui_error_show(ui_tr("files.no_java"));
		return -ENOENT;
	}
	return ui_app_launch("j2me", path, false);
}

static int open_page(const struct fw89_target *t, const char *id) {
	const struct fw89_settings_page *p = page_of(id, strlen(id));
	char arg[64];
	if (!p || !ui_image_app(p->app ? p->app : "settings"))
		return gone(t, "target.no_page");
	if (p->app)
		return ui_app_launch(p->app, p->arg, true);
	snprintf(arg, sizeof(arg), "page:%s", id);
	return ui_app_launch("settings", arg, true);
}

int fw89_target_open(const struct fw89_target *t) {
	if (fw89_target_is(t->id, "folder:"))
		return ui_app_launch("shortcuts", t->id, true);
	const char *s, *id = id_now(t->id);
	if (!t->id[0])
		return -EINVAL;
	if ((s = fw89_target_is(id, FW89_TARGET_NUMBER))) {
		fw89_dial(s);
		return 0;
	}
	if ((s = fw89_target_is(id, FW89_TARGET_APP)))
		return open_app(t, s);
	if ((s = fw89_target_is(id, FW89_TARGET_JAVA)))
		return open_java(t, s);
	if ((s = fw89_target_is(id, FW89_TARGET_PAGE)))
		return open_page(t, s);
	return gone(t, "target.no_page");
}

/* --- The main menu's places and the idle screen's softkeys ------------------------------------ */

bool fw89_menu_get(unsigned place, struct fw89_target *out) {
	const char *id, *name;
	bool own;
	menu_store_get(place, &id, &name, &own);
	const char *app = fw89_target_is(id, FW89_TARGET_APP);
	if (!id[0] || (!own && app && !ui_image_app(app))) {
		out->id[0] = out->name[0] = 0;
		return false;
	}
	copy(out->id, sizeof(out->id), id);
	copy(out->name, sizeof(out->name), name);
	return true;
}

static void name_it(struct fw89_target *t) {
	struct fw89_target_look look;
	if (!t->id[0] || t->name[0])
		return;
	fw89_target_look(t, &look);
	strcpy(t->name, look.name);
}

int fw89_menu_set(unsigned place, const struct fw89_target *t) {
	struct fw89_target v = {0};
	if (t)
		v = *t;
	name_it(&v);
	return menu_store_set(&(struct menu_change){place, v.id, v.name}, 1);
}

int fw89_menu_swap(unsigned a, unsigned b) {
	struct fw89_target x, y;
	fw89_menu_get(a, &x);
	fw89_menu_get(b, &y);
	name_it(&x);
	name_it(&y);
	const struct menu_change c[] = {{a, y.id, y.name}, {b, x.id, x.name}};
	return menu_store_set(c, 2);
}

int fw89_menu_reset(void) {
	return menu_store_reset(0, FW89_MENU_PLACES);
}

int fw89_softkeys_reset(void) {
	return menu_store_reset(FW89_PLACE_SOFT_LEFT, FW89_PLACES - FW89_PLACE_SOFT_LEFT);
}

int fw89_places_reset(void) {
	return menu_store_reset(0, FW89_PLACES);
}

void fw89_place_label(unsigned place, char *buf, size_t len) {
	static struct fw89_target t;
	struct fw89_target_look look;
	buf[0] = 0;
	if (!fw89_menu_get(place, &t))
		return;
	const char *app = fw89_target_is(t.id, FW89_TARGET_APP);
	const struct fw89_app_def *def = app ? ui_image_app(app) : NULL;
	if (def) {
		copy(buf, len, ui_tr(def->name));
	} else if (fw89_target_is(t.id, FW89_TARGET_JAVA) && t.name[0]) {
		/* The idle screen is drawn every minute: no look at the card for its jar. */
		copy(buf, len, t.name);
	} else {
		fw89_target_look(&t, &look);
		copy(buf, len, look.name);
	}
}
