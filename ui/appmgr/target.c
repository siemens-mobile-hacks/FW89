/* SPDX-License-Identifier: MIT */
/*
 * Targets (fw89/system/target.h; doc/ui/README.md, "Targets"): what they are called, whether they
 * are there, and opening them; the pages of Settings, the main menu's places and the idle screen's
 * keys.
 */
#include <fw89/system/bus.h>
#include <errno.h>
#include <stdlib.h>
#include <strings.h>
#include <fw89/launchable.h>
#include <fw89/system/jars.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fw89/bluetooth.h>
#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/system/program.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>

#include "ui/core.h"
#include "ui/keys.h"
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
        {{"appearance/wallpaper", "target.wallpaper", FW89_ICON_FILE_IMAGE, NULL, NULL}, ALWAYS},
        {{"appearance/status-bar", "settings.status_bar", FW89_ICON_BATTERY_FULL, NULL, NULL}, ALWAYS},
        {{"appearance/widgets", "extras.widget", FW89_ICON_CLOCK, NULL, NULL}, ALWAYS},
        {{"appearance/switcher", "settings.task_switcher", FW89_ICON_CARDS, NULL, NULL}, ALWAYS},
        {{"appearance/launcher", "ui.launcher", FW89_ICON_SQUARES_FOUR, NULL, NULL}, ALWAYS},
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
#if UI_HAS_GSM
        {{"keyboard/speed", "speeddial.name", FW89_ICON_DEVICE_MOBILE, "shortcuts", "speed"}, ALWAYS},
#endif
        {{"keyboard/idle", "ui.idle_screen", FW89_ICON_CLOCK, "shortcuts", "idle"}, ALWAYS},
        {{"keyboard/menu", "mainmenu.name", FW89_ICON_LIST, "shortcuts", "menu"}, ALWAYS},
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
        {{"battery", "settings.battery", FW89_ICON_BATTERY_FULL, NULL, NULL}, ALWAYS},
        {{"battery/statistics", "history.stats", FW89_ICON_BATTERY_FULL, NULL, NULL}, ALWAYS},
        {{"about", "settings.about", FW89_ICON_INFO, "about", NULL}, LEGACY},
};
#define N_PAGES (sizeof(pages) / sizeof(pages[0]))

static bool page_here(unsigned i) {
	if (pages[i].needs != ALWAYS && pages[i].needs != LEGACY && CABLE_IMAGE)
		return false;
	return pages[i].needs != BLUETOOTH || (!UI_SHELL_ONLY && fw89_bluetooth_is_supported());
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
        {FW89_TARGET_PAGE "shortcuts", FW89_TARGET_PAGE "keyboard"},
        {FW89_TARGET_PAGE "keyboard/shortcuts", FW89_TARGET_PAGE "keyboard"},
        {FW89_TARGET_PAGE "keyboard/shortcuts/speed", FW89_TARGET_PAGE "keyboard/speed"},
        {FW89_TARGET_PAGE "keyboard/shortcuts/idle", FW89_TARGET_PAGE "keyboard/idle"},
        {FW89_TARGET_PAGE "keyboard/shortcuts/menu", FW89_TARGET_PAGE "keyboard/menu"},
        {FW89_TARGET_PAGE "shortcuts/speed", FW89_TARGET_PAGE "keyboard/speed"},
        {FW89_TARGET_PAGE "shortcuts/idle", FW89_TARGET_PAGE "keyboard/idle"},
        {FW89_TARGET_PAGE "shortcuts/menu", FW89_TARGET_PAGE "keyboard/menu"},
        {FW89_TARGET_PAGE "keys", FW89_TARGET_PAGE "keyboard/keys"},
        {FW89_TARGET_PAGE "display/switcher", FW89_TARGET_PAGE "appearance/switcher"},
        {FW89_TARGET_PAGE "display/theme", FW89_TARGET_PAGE "appearance/theme"},
        {FW89_TARGET_PAGE "display/icons", FW89_TARGET_PAGE "appearance/icons"},
        {FW89_TARGET_PAGE "display/fonts", FW89_TARGET_PAGE "appearance/fonts"},
        {FW89_TARGET_PAGE "display/icons/apps", FW89_TARGET_PAGE "appearance/icons/apps"},
        {FW89_TARGET_PAGE "display/icons/system", FW89_TARGET_PAGE "appearance/icons/system"},
        {FW89_TARGET_PAGE "display/icons/status", FW89_TARGET_PAGE "appearance/icons/status"},
        {FW89_TARGET_PAGE "about/battery", FW89_TARGET_PAGE "battery"},
        {FW89_TARGET_PAGE "about/battery/statistics", FW89_TARGET_PAGE "battery/statistics"},
        {FW89_TARGET_APP "speeddial", FW89_TARGET_PAGE "keyboard/speed"},
        {FW89_TARGET_APP "mainmenu", FW89_TARGET_PAGE "keyboard/menu"},
        {FW89_TARGET_PAGE "display/menu", FW89_TARGET_PAGE "keyboard/menu"},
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

/* --- What the idle screen's keys can do ------------------------------------------------------- */

#define SMALL(name) (UI_DENSITY_COMPACT ? name "_short" : name)

enum { ANY, DIGIT, PHONE, FULL };

static const struct {
	const char *id, *name;
	uint16_t icon;
	uint8_t needs;
} idle_actions[] = {
        {FW89_TARGET_DIAL, SMALL("shortcuts.dial"), FW89_ICON_DEVICE_MOBILE, DIGIT},
        {FW89_TARGET_MENU, "mainmenu.name", FW89_ICON_SQUARES_FOUR, ANY},
        {FW89_TARGET_ACTION "call-list", "shortcuts.call_list", FW89_ICON_DEVICE_MOBILE, PHONE},
        {FW89_TARGET_ACTION "switcher", "keys.act.switcher_short", FW89_ICON_CARDS, ANY},
        {FW89_TARGET_ACTION "now-playing", "music.now_playing", FW89_ICON_MUSIC_NOTES, FULL},
        {FW89_TARGET_ACTION "play-pause", "keys.key.play_pause", FW89_ICON_PLAY, FULL},
        {FW89_TARGET_ACTION "next", "keys.act.next", FW89_ICON_SKIP_FORWARD, FULL},
        {FW89_TARGET_ACTION "previous", "keys.act.previous", FW89_ICON_SKIP_BACK, FULL},
        {FW89_TARGET_ACTION "volume-up", "keys.key.volume_up", FW89_ICON_SPEAKER_HIGH, FULL},
        {FW89_TARGET_ACTION "volume-down", "keys.key.volume_down", FW89_ICON_SPEAKER_LOW, FULL},
        {FW89_TARGET_ACTION "lock", SMALL("keys.act.lock"), FW89_ICON_LOCK_SIMPLE, ANY},
        {FW89_TARGET_ACTION "screen-off", "keys.act.screen_off", FW89_ICON_POWER, ANY},
};
#define N_IDLE_ACTIONS (sizeof(idle_actions) / sizeof(idle_actions[0]))

static bool idle_action_here(unsigned i) {
	return idle_actions[i].needs == PHONE  ? UI_HAS_GSM
	       : idle_actions[i].needs == FULL ? !UI_SHELL_ONLY
	                                       : true;
}

static void look_action(const char *id, struct fw89_target_look *out) {
	out->missing = true;
	for (unsigned i = 0; i < N_IDLE_ACTIONS; i++) {
		const char *sign = idle_actions[i].needs == DIGIT ? fw89_target_is(id, idle_actions[i].id) : NULL;
		if ((!sign && strcmp(id, idle_actions[i].id)) || !idle_action_here(i))
			continue;
		const char *name = ui_tr(idle_actions[i].name), *at = sign ? strstr(name, "{v}") : NULL;
		if (at)
			snprintf(out->name, sizeof(out->name), "%.*s%s%s", (int)(at - name), name, sign, at + 3);
		else
			snprintf(out->name, sizeof(out->name), "%s", name);
		out->icon = idle_actions[i].icon;
		out->missing = false;
		return;
	}
}

bool fw89_idle_action_at(unsigned place, unsigned index, struct fw89_target *out) {
	bool digit = place >= FW89_PLACE_DIGITS && place < FW89_PLACES;
	for (unsigned i = 0; i < N_IDLE_ACTIONS; i++) {
		bool dial = idle_actions[i].needs == DIGIT;
		if ((dial && !digit) || !idle_action_here(i) || index--)
			continue;
		memset(out, 0, sizeof(*out));
		snprintf(out->id, sizeof(out->id), "%s%.1s", idle_actions[i].id,
		        dial ? &"123456789*0#"[place - FW89_PLACE_DIGITS] : "");
		return true;
	}
	return false;
}

/* --- Looking one up --------------------------------------------------------------------------- */

/* snprintf's formatting costs more than the copy, and the menu does a dozen each time it opens. */
static void copy(char *out, size_t len, const char *s) {
	size_t n = strnlen(s, len - 1);
	memcpy(out, s, n);
	out[n] = 0;
}

const char *fw89_app_menu_name(const struct fw89_app_definition *def) {
	return ui_tr(!strcmp(def->id, "phonemenu") ? "ui.phone_menu"
	             : !strcmp(def->id, "music") ? "ui.mediaplayer"
	             : !strcmp(def->id, "files") ? "ui.explorer"
	                                         : def->name);
}

bool ui_app_missing(const struct fw89_app_definition *def) {
	return def->create == ui_package_create && !fw89_store_has(def->id);
}

bool ui_sim_menu_any(void);

static bool visible_app(const char *id) {
	const struct fw89_app_definition *def = ui_image_app(id);
	if (def)
		return !def->hidden_in_menu && (strcmp(id, "simmenu") || ui_sim_menu_any());
	struct fw89_store_item it;
	int i = fw89_store_find(id);
	return i >= 0 && !fw89_store_item(i, &it) && !it.hidden && !it.launcher &&
	        it.kind == FW89_MODULE_UI && it.state == FW89_STORE_READY;
}

static void look_app(const char *id, struct fw89_target_look *out) {
	const struct fw89_app_definition *def = ui_image_app(id);
	out->app = id;
	if (def) {
		copy(out->name, sizeof(out->name), fw89_app_menu_name(def));
		out->icon = def->icon;
		out->missing = ui_app_missing(def);
		return;
	}
	struct fw89_store_item it;
	int i = fw89_store_find(id);
	out->icon = FW89_ICON_SQUARES_FOUR;
	out->data = true;
	if (i >= 0 && !fw89_store_item(i, &it) && it.kind == FW89_MODULE_UI && it.state == FW89_STORE_READY && !it.launcher) {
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
		        !UI_SHELL_ONLY && fw89_contact_find_by_number(s, NULL, out->name, sizeof(out->name)) == 1;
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
	} else if (fw89_target_is(id, FW89_TARGET_ACTION)) {
		look_action(id, out);
	} else {
		out->missing = t->id[0] != 0; /* a kind of a later version */
	}
	if (!out->name[0])
		snprintf(out->name, sizeof(out->name), "%.*s", (int)sizeof(out->name) - 1,
		        t->name[0] ? t->name : t->id);
}

bool fw89_target_app_at(unsigned index, struct fw89_target *out) {
	const struct fw89_app_definition *def;
	struct fw89_store_item it;
	const char *id = NULL;
	for (unsigned i = 0; !id && (def = ui_image_app_at(i)); i++) {
		bool there = def->create != ui_package_create || fw89_store_has(def->id);
		bool listed = !def->hidden_in_menu || !strcmp(def->id, "about") || !strcmp(def->id, "phonemenu");
		if (listed && there && index-- == 0)
			id = def->id;
	}
	for (int i = 0; !id && !fw89_store_item(i, &it); i++)
		if (it.kind == FW89_MODULE_UI && !it.hidden && !it.launcher && it.state == FW89_STORE_READY && !ui_image_app(it.name) && index-- == 0)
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
	char path[64], why[FW89_STORE_TEXT_SIZE];
	if (ui_image_app(id)) /* it says itself why it can't */
		/* Apps may have been left on its other list, Settings → Apps. */
		return ui_app_launch(id, strcmp(id, "apps") ? NULL : "programs", false);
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
		bool card = !strncmp(path, FW89_FOLDER_CARD "/", sizeof(FW89_FOLDER_CARD));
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
		fw89_call_dial(s);
		return 0;
	}
	if ((s = fw89_target_is(id, FW89_TARGET_APP)))
		return open_app(t, s);
	if ((s = fw89_target_is(id, FW89_TARGET_JAVA)))
		return open_java(t, s);
	if ((s = fw89_target_is(id, FW89_TARGET_PAGE)))
		return open_page(t, s);
	if (fw89_target_is(id, FW89_TARGET_ACTION) && ui_idle_action(id))
		return 0;
	return gone(t, "target.no_page");
}

/* --- The main menu's places and the idle screen's keys ---------------------------------------- */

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

int fw89_idle_keys_reset(void) {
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
	const struct fw89_app_definition *def = app ? ui_image_app(app) : NULL;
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

/* App names belong to the snapshot. Java entries are indices into a retained cache, so
 * neither a filter nor sorting copies a 255-byte path per program. */
struct launch_entry {
	const struct jars *jars;
	unsigned index;
	char *app;
};

struct fw89_launchable_list {
	struct fw89_launchable_list *next;
	fw89_app *owner;
	struct jars jars;
	struct launch_entry *items;
	unsigned count, capacity;
};

static fw89_launchable_list *snapshots;

static int launch_kind(const struct fw89_launchable *item) {
	if (!item || !memchr(item->id, 0, sizeof(item->id)) ||
	        !memchr(item->name, 0, sizeof(item->name)) ||
	        jar_utf8(item->id, sizeof(item->id)) < 0 || jar_utf8(item->name, sizeof(item->name)) < 0)
		return -EINVAL;
	const char *v = strchr(item->id, ':');
	if (!v || !*++v || !strcmp(v, "..") || !strncmp(v, "../", 3) ||
	        strstr(v, "/../") || (strlen(v) >= 3 && !strcmp(v + strlen(v) - 3, "/..")) || strchr(v, '\\') || strstr(v, "//"))
		return -EINVAL;
	if (fw89_target_is(item->id, FW89_TARGET_APP) && strlen(v) <= 31 &&
	        !v[strspn(v, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-." )])
		return FW89_LAUNCHABLE_KIND_APP;
	if (fw89_target_is(item->id, FW89_TARGET_NUMBER)) {
		const char *p = v + (*v == '+');
		if (*p && strlen(v) <= FW89_PHONE_NUMBER_MAX && !p[strspn(p, "0123456789*#pw")])
			return FW89_LAUNCHABLE_KIND_PHONE_NUMBER;
	}
	if (fw89_target_is(item->id, FW89_TARGET_PAGE) && v[0] != '/' &&
	        !v[strspn(v, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-./")])
		return FW89_LAUNCHABLE_KIND_SETTINGS_PAGE;
	if (fw89_target_is(item->id, FW89_TARGET_JAVA) &&
	        (!strncmp(v, "/data/", 6) || !strncmp(v, "/card/", 6)) &&
	        !strstr(v, "/./") && !strcasecmp(fw89_path_extension(v), "jar"))
		return FW89_LAUNCHABLE_KIND_JAVA;
	return -EINVAL;
}

int fw89_launchable_get_info(const struct fw89_launchable *item, struct fw89_launchable_info *out) {
	int kind = launch_kind(item);
	if (!out || kind < 0)
		return -EINVAL;
	struct fw89_target t = {0};
	struct fw89_target_look look = {0};
	strcpy(t.id, item->id);
	strcpy(t.name, item->name);
	if (kind == FW89_LAUNCHABLE_KIND_JAVA) {
		struct jars jars = {0};
		look.missing = true;
		look.data = true;
		look.icon = FW89_ICON_COFFEE;
		if (jars_get(&jars)) {
			for (unsigned i = 0; i < jars.n; i++)
				if (!strcmp(jars_path(&jars, i), item->id + 5)) {
					char name[FW89_JAVA_NAME_MAX + 1];
					copy(look.name, sizeof(look.name), jars_title(&jars, i, name));
					look.missing = false;
					break;
				}
			jars_put(&jars);
		}
	} else {
		fw89_target_look(&t, &look);
		if (kind == FW89_LAUNCHABLE_KIND_APP && !visible_app(item->id + 4))
			look.missing = true;
	}
	*out = (struct fw89_launchable_info){.icon = look.icon, .is_missing = look.missing,
	        .name_scrolls = look.data, .app_id = kind == FW89_LAUNCHABLE_KIND_JAVA ? item->id :
	                kind == FW89_LAUNCHABLE_KIND_APP ? item->id + 4 : NULL};
	copy(out->name, sizeof(out->name),
	        look.missing || !look.name[0] ? (item->name[0] ? item->name : item->id) : look.name);
	return 0;
}

static const char *entry_name(const struct launch_entry *e, char *name) {
	return e->jars ? jars_title(e->jars, e->index, name) : e->app + strlen(e->app) + 1;
}

static int compare_entries(const void *a, const void *b) {
	const struct launch_entry *x = a, *y = b;
	char left[FW89_JAVA_NAME_MAX + 1], right[FW89_JAVA_NAME_MAX + 1];
	int cmp = fw89_name_compare(entry_name(x, left), entry_name(y, right));
	if (cmp)
		return cmp;
	if (!x->jars || !y->jars)
		return x->jars ? 1 : y->jars ? -1 : strcmp(x->app, y->app);
	return strcmp(jars_path(x->jars, x->index), jars_path(y->jars, y->index));
}

static int append_entry(fw89_launchable_list *list, const char *id, const char *name, unsigned i) {
	if (list->count == list->capacity) {
		unsigned capacity = list->capacity ? list->capacity * 2 : 16;
		struct launch_entry *items = realloc(list->items, capacity * sizeof(*items));
		if (!items)
			return -ENOMEM;
		list->capacity = capacity;
		list->items = items;
	}
	struct launch_entry *e = &list->items[list->count];
	*e = (struct launch_entry){.jars = id ? NULL : &list->jars, .index = i};
	if (id) {
		size_t n = strlen(id) + 1;
		e->app = malloc(n + strlen(name) + 1);
		if (!e->app)
			return -ENOMEM;
		memcpy(e->app, id, n);
		strcpy(e->app + n, name);
	}
	list->count++;
	return 0;
}

void fw89_launchable_list_close(fw89_launchable_list *list) {
	if (!list)
		return;
	fw89_launchable_list **p = &snapshots;
	while (*p && *p != list)
		p = &(*p)->next;
	if (!*p)
		return;
	*p = list->next;
	for (unsigned i = 0; i < list->count; i++)
		free(list->items[i].app);
	free(list->items);
	jars_put(&list->jars);
	free(list);
}

void ui_launchable_close_app(fw89_app *app) {
	fw89_launchable_list *next;
	for (fw89_launchable_list *list = snapshots; list; list = next) {
		next = list->next;
		if (list->owner == app)
			fw89_launchable_list_close(list);
	}
}

bool fw89_name_matches_typed_digits(const char *name, const char *digits) {
	return name && digits && !digits[strspn(digits, "0123456789")] &&
	       (!*digits || fw89_name_matches(name, digits));
}

int fw89_launchable_list_open(fw89_app *app, uint32_t kinds, const char *digits,
        fw89_launchable_list **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!app || !kinds || (kinds & ~(FW89_LAUNCHABLE_KIND_APP | FW89_LAUNCHABLE_KIND_JAVA)) ||
	        (digits && digits[strspn(digits, "0123456789")]))
		return -EINVAL;
	fw89_launchable_list *list = calloc(1, sizeof(*list));
	if (!list)
		return -ENOMEM;
	list->next = snapshots;
	snapshots = list;
	list->owner = app;
	int err = 0;
	if ((kinds & FW89_LAUNCHABLE_KIND_JAVA) && ui_image_app("j2me") && !jars_get(&list->jars))
		err = -EAGAIN;
	if (kinds & FW89_LAUNCHABLE_KIND_APP) {
		struct fw89_target t;
		for (unsigned i = 0; !err && fw89_target_app_at(i, &t); i++) {
			if (!visible_app(t.id + 4))
				continue;
			struct fw89_target_look look;
			fw89_target_look(&t, &look);
			if (!look.missing && (!digits || fw89_name_matches_typed_digits(look.name, digits)))
				err = append_entry(list, t.id, look.name, 0);
		}
	}
	for (unsigned i = 0; !err && i < list->jars.n; i++) {
		char name[FW89_JAVA_NAME_MAX + 1];
		const char *title = jars_title(&list->jars, i, name);
		if (!digits || fw89_name_matches_typed_digits(title, digits))
			err = append_entry(list, NULL, NULL, i);
	}
	if (err) {
		fw89_launchable_list_close(list);
		return err;
	}
	if (list->count > 1)
		qsort(list->items, list->count, sizeof(*list->items), compare_entries);
	*out = list;
	return 0;
}

unsigned fw89_launchable_list_count(const fw89_launchable_list *list) {
	return list ? list->count : 0;
}

int fw89_launchable_list_get(const fw89_launchable_list *list, unsigned index,
        struct fw89_launchable *out) {
	if (!list || !out)
		return -EINVAL;
	if (index >= list->count)
		return -ENOENT;
	const struct launch_entry *e = &list->items[index];
	char name[FW89_JAVA_NAME_MAX + 1];
	*out = (struct fw89_launchable){0};
	if (e->jars)
		snprintf(out->id, sizeof(out->id), "java:%s", jars_path(e->jars, e->index));
	else
		strcpy(out->id, e->app);
	copy(out->name, sizeof(out->name), entry_name(e, name));
	return 0;
}

int fw89_launchable_open(const struct fw89_launchable *item) {
	struct fw89_launchable_info info;
	int err = fw89_launchable_get_info(item, &info);
	if (err || info.is_missing)
		return err ? err : -ENOENT;
	struct fw89_target t;
	strcpy(t.id, item->id);
	strcpy(t.name, item->name);
	return fw89_target_open(&t);
}
