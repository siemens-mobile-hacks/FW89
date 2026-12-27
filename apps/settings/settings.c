/* SPDX-License-Identifier: MIT */
/*
 * Settings (doc/ui/README.md, "Settings"): sound, display, date and time (datetime.c), language,
 * keypad lock, storage, reset, About and Bluetooth. Bluetooth reflects the live controller.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/system/card.h>
#include <fw89/system/idle.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>
#include <fw89/t9.h>

#include "settings.h"

/* --- Values --------------------------------------------------------------------------------- */

#define SYS_COUNT (FW89_SYS_SWITCHER_LIST + 1)

/* The running clock's caps (D65), fastest first. */
#if defined(FW89_SGOLD_FULL)
/* SGOLD: the stock's 104, 52 and 26 MHz and the AHB's 208 (platform/cpu.h). */
#define CPU_DEFAULT_MHZ 104
static const int16_t cpu_caps[] = {208, CPU_DEFAULT_MHZ, 52, 26};
#else
#define CPU_DEFAULT_MHZ 208
static const int16_t cpu_caps[] = {CPU_DEFAULT_MHZ, 104, 52};
#endif
#define N_CPU_CAPS (sizeof(cpu_caps) / sizeof(cpu_caps[0]))

static int32_t vals[SYS_COUNT] = {
        [FW89_SYS_LANGUAGE] = 0,
        [FW89_SYS_CLOCK_24H] = 1,
        [FW89_SYS_TIMEZONE_MIN] = 0,
        [FW89_SYS_VOLUME] = 9,
        [FW89_SYS_KEY_TONES] = 8,
        [FW89_SYS_EQ] = FW89_EQ_FLAT,
        [FW89_SYS_PAUSE_ON_UNPLUG] = 1,
        [FW89_SYS_BRIGHTNESS] = 5,
        [FW89_SYS_BACKLIGHT_S] = 30,
        [FW89_SYS_AUTOLOCK_S] = 0,
        [FW89_SYS_LEGACY_CP1251] = 0,
        [FW89_SYS_KEY_CLICKS] = 0,
        [FW89_SYS_SLIDER_LOCK] = FW89_SLIDER_LOCK_IDLE,
        [FW89_SYS_CPU_WIDGET] = 0,
        [FW89_SYS_CPU_MAX_MHZ] = CPU_DEFAULT_MHZ,
        [FW89_SYS_RAM_WIDGET] = 0,
        [FW89_SYS_TIME_AUTO] = 1,
        [FW89_SYS_BATTERY_PERCENT] = FW89_PERCENT_INSIDE,
};
static int setting; /* inside st_set: the id whose FW89_EV_SETTING needs no reading back */

static void load(int id) {
	int32_t v;
	if (fw89_sys_get(id, &v) == 0)
		vals[id] = v;
}

int32_t st_get(int id) {
	return id > 0 && id < SYS_COUNT ? vals[id] : 0;
}

int st_set(int id, int32_t value) {
	setting = id;
	int ret = fw89_sys_set(id, value);
	setting = 0;
	if (!ret)
		vals[id] = value;
	else {
		load(id);
		if (id != FW89_SYS_CPU_MAX_MHZ && (id < FW89_SYS_T9 || id >= FW89_SYS_TIME_AUTO))
			fw89_error(fw89_tr("settings.save_failed"));
	}
	return ret;
}

static fw89_screen *storage; /* while it is open */

static void on_event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type == FW89_EV_CARD && storage)
		fw89_list_refresh(storage);
	if (ev->type == FW89_EV_SETTING && ev->u.setting.id != setting &&
	        ev->u.setting.id < SYS_COUNT) {
		load(ev->u.setting.id);
		datetime_changed();
	}
#ifndef FW89_SGOLD_FULL
	phone_event(ev);
#endif
}

/* --- Text ----------------------------------------------------------------------------------- */

const char *st_subst(char *buf, size_t len, const char *key, const char *v) {
	const char *t = fw89_tr(key), *at = strstr(t, "{v}");
	if (!at)
		snprintf(buf, len, "%s", t);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, v, at + 3);
	return buf;
}

const char *st_duration(char *buf, size_t len, int32_t seconds) {
	char n[12];
	bool min = seconds >= 60 && seconds % 60 == 0;
	snprintf(n, sizeof(n), "%ld", (long)(min ? seconds / 60 : seconds));
	return st_subst(buf, len, min ? "settings.min" : "settings.sec", n);
}

const char *st_size(char *buf, size_t len, uint64_t bytes) {
	unsigned unit = 0;
	uint64_t scale = 1;
	while (unit < 3 && bytes >= scale * 1024) {
		scale *= 1024;
		unit++;
	}
	char ukey[32];
	snprintf(ukey, sizeof(ukey), "settings.units.%u", unit);
	uint64_t tenths = (bytes * 10 + scale / 2) / scale;
	if (unit == 0 || tenths >= 1000)
		snprintf(buf, len, "%llu %s", (unsigned long long)((tenths + 5) / 10), fw89_tr(ukey));
	else
		snprintf(buf, len, "%llu%s%llu %s", (unsigned long long)(tenths / 10),
		        fw89_tr("settings.decimal"), (unsigned long long)(tenths % 10), fw89_tr(ukey));
	return buf;
}

bool st_space(const char *dir, uint64_t *avail, uint64_t *total) {
	return fw89_fs_space(dir, avail, total, NULL);
}

const char *st_free_text(char *buf, size_t len, const char *dir) {
	uint64_t avail, total;
	struct fw89_status st;
	fw89_status_get(&st);
	bool card = !strcmp(dir, FW89_DIR_CARD);
	if ((card && st.card != FW89_CARD_MOUNTED) || !st_space(dir, &avail, &total)) {
		snprintf(buf, len, "%s", fw89_tr(card ? "settings.no_card" : "settings.unknown"));
		return buf;
	}
	char size[24];
	return st_subst(buf, len, "settings.free", st_size(size, sizeof(size), avail));
}

static void slider(struct fw89_row *r, const char *key, int32_t level, int max, char *buf) {
	snprintf(buf, 12, "%ld", (long)level);
	r->kind = FW89_ROW_SLIDER;
	r->label = fw89_tr(key);
	r->value = buf;
	r->level = (uint8_t)level;
	r->max = (uint8_t)max;
}

static void radio(struct fw89_row *r, const char *label, bool on) {
	r->label = label;
	r->tail = FW89_TAIL_RADIO;
	r->on = on;
}

static void toggle(struct fw89_row *r, const char *key, bool on) {
	r->label = fw89_tr(key);
	r->tail = FW89_TAIL_TOGGLE;
	r->on = on;
}

static bool left_right(const struct fw89_key *k) {
	return (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) &&
	       (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT);
}

/* Left/Right on a slider row: one step within min..max. */
static void step(fw89_screen *s, int id, int min, int max, const struct fw89_key *k) {
	int32_t v = st_get(id) + (k->role == FW89_ROLE_RIGHT ? 1 : -1);
	if (v < min || v > max)
		return;
	st_set(id, v);
	fw89_list_set_focus(s, fw89_list_focus(s));
}

static void back_softkeys(fw89_screen *s, bool centre) {
	fw89_softkeys(s, NULL, centre ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

/* --- Sound ---------------------------------------------------------------------------------- */

enum {
	S_PROFILE,
	S_RINGTONE,
	S_MESSAGE_TONE,
	S_VIBRATION,
	S_MESSAGE_VIBRATION,
	S_MEDIA,
	S_TONES,
	S_CLICKS,
	S_EQ,
	S_UNPLUG,
	S_COUNT
};

static const struct fw89_screen_def eq_def;

static const char *eq_name(int eq) {
	static char key[32];
	snprintf(key, sizeof(key), "music.eq_names.%d", eq);
	return fw89_tr(key);
}

static void sound_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[2][12], name[2][FW89_NAME_MAX_DATA * 3 + 1];
	char tone[FW89_RINGTONE_MAX];
	switch (i) {
		case S_PROFILE:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_BELL;
			r->label = fw89_tr("sound.profile");
			r->sub = profile_summary();
			r->tail = FW89_TAIL_NEXT;
			break;
		case S_RINGTONE:
		case S_MESSAGE_TONE:
			fw89_ringtone_get((int)i - S_RINGTONE, tone, sizeof(tone));
			fw89_ringtone_name(tone, name[i - S_RINGTONE], sizeof(name[0]));
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_MUSIC_NOTES;
			r->label = fw89_tr(i == S_RINGTONE ? "sound.tone_call" : "sound.tone_message");
			r->sub = name[i - S_RINGTONE];
			r->flags = tone[0] == '/' ? FW89_ROW_DATA2 : 0;
			r->tail = FW89_TAIL_NEXT;
			break;
		case S_VIBRATION:
		case S_MESSAGE_VIBRATION:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_VIBRATE;
			r->label = fw89_tr(i == S_VIBRATION ? "sound.vibration_call" : "sound.vibration_message");
			r->sub = fw89_vibration_name((int)i - S_VIBRATION);
			r->tail = FW89_TAIL_NEXT;
			break;
		case S_MEDIA:
			slider(r, "settings.media", st_get(FW89_SYS_VOLUME), FW89_VOLUME_MAX, v[0]);
			break;
		case S_TONES:
			slider(r, "settings.tones", st_get(FW89_SYS_KEY_TONES), FW89_VOLUME_MAX, v[1]);
			break;
		case S_CLICKS:
			toggle(r, "settings.key_clicks", st_get(FW89_SYS_KEY_CLICKS));
			break;
		case S_EQ:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_EQUALIZER;
			r->label = fw89_tr("settings.equalizer");
			r->sub = eq_name(st_get(FW89_SYS_EQ));
			r->tail = FW89_TAIL_NEXT;
			break;
		default:
			toggle(r, "settings.pause_unplug", st_get(FW89_SYS_PAUSE_ON_UNPLUG));
			break;
	}
}

static void sound_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.sound"));
	fw89_list(s, S_COUNT, -1, sound_row, 0);
	back_softkeys(s, true);
}

static bool sound_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focus(s);
	if (!left_right(k) || (f != S_MEDIA && f != S_TONES))
		return false;
	step(s, f == S_MEDIA ? FW89_SYS_VOLUME : FW89_SYS_KEY_TONES, 0, FW89_VOLUME_MAX, k);
	if (f == S_TONES)
		fw89_audio_beep(FW89_BEEP_KEY);
	return true;
}

static void sound_activate(fw89_screen *s, unsigned row) {
	if (row == S_PROFILE) {
		profiles_push(fw89_screen_app(s));
		return;
	} else if (row == S_RINGTONE || row == S_MESSAGE_TONE) {
		fw89_ringtone_pick(fw89_screen_app(s), (int)row - S_RINGTONE);
		return;
	} else if (row == S_VIBRATION || row == S_MESSAGE_VIBRATION) {
		fw89_vibration_pick(fw89_screen_app(s), (int)row - S_VIBRATION);
		return;
	} else if (row == S_CLICKS)
		st_set(FW89_SYS_KEY_CLICKS, !st_get(FW89_SYS_KEY_CLICKS));
	else if (row == S_UNPLUG)
		st_set(FW89_SYS_PAUSE_ON_UNPLUG, !st_get(FW89_SYS_PAUSE_ON_UNPLUG));
	else if (row == S_EQ) {
		fw89_screen_push(fw89_screen_app(s), &eq_def, NULL);
		return;
	}
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def sound_def = {
        .id = "sound", .build = sound_build, .key = sound_key, .activate = sound_activate};

/* The presets; the custom curve isn't settable through the SDK. */
static const uint8_t eqs[] = {FW89_EQ_FLAT, FW89_EQ_BASS, FW89_EQ_TREBLE, FW89_EQ_VOCAL,
        FW89_EQ_ROCK, FW89_EQ_POP, FW89_EQ_JAZZ, FW89_EQ_CLASSICAL};
#define N_EQS (sizeof(eqs) / sizeof(eqs[0]))

static void eq_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, eq_name(eqs[i]), st_get(FW89_SYS_EQ) == eqs[i]);
}

static void eq_build(fw89_screen *s) {
	unsigned focus = 0;
	for (unsigned i = 0; i < N_EQS; i++)
		if (eqs[i] == st_get(FW89_SYS_EQ))
			focus = i;
	fw89_title(s, fw89_tr("settings.equalizer"));
	fw89_list(s, N_EQS, FW89_ROW_SINGLE, eq_row, focus);
	back_softkeys(s, true);
}

static void eq_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYS_EQ, eqs[row])) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def eq_def = {
        .id = "equalizer", .build = eq_build, .activate = eq_activate};

void st_line(char *buf, size_t len, const char *key, const char *text) {
	size_t n = strlen(buf);
	if (!text[0])
		return;
	if (key)
		snprintf(buf + n, len - n, "%s%s: %s", n ? "\n" : "", fw89_tr(key), text);
	else
		snprintf(buf + n, len - n, "%s%s", n ? "\n" : "", text);
}

/* --- Display -------------------------------------------------------------------------------- */

enum { D_BRIGHTNESS, D_BACKLIGHT, D_COUNT };

#define BRIGHTNESS_MAX 5

static const struct fw89_screen_def backlight_def, percent_def, switcher_def;

static const char *const percents[] = {
        [FW89_PERCENT_OFF] = "settings.percent_off",
        [FW89_PERCENT_BESIDE] = "settings.percent_beside",
        [FW89_PERCENT_INSIDE] = "settings.percent_inside",
};
#define N_PERCENTS (sizeof(percents) / sizeof(percents[0]))

static const char *switcher_look(bool list) {
	return fw89_tr(list ? "settings.look_list" : "settings.look_cards");
}

static const char *slot_title(bool top) {
	return fw89_tr(top ? "extras.widget_top" : "extras.widget_bottom");
}

static void widget_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = slot_title(i == 0);
	r->sub = fw89_idle_widget_name(fw89_idle_get(i == 0));
	r->tail = FW89_TAIL_NEXT;
}

static void widgets_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("extras.widget"));
	fw89_list(s, 2, FW89_ROW_DOUBLE, widget_row, 0);
	back_softkeys(s, true);
}

static void widget_chosen(fw89_screen *s, int index) {
	if (index < 0)
		return;
	if (fw89_idle_set(fw89_list_focus(s) == 0, index))
		fw89_error(fw89_tr("settings.save_failed"));
	else
		fw89_list_refresh(s);
}

static void widget_activate(fw89_screen *s, unsigned row) {
	const char *items[FW89_IDLE_COUNT];
	for (unsigned i = 0; i < FW89_IDLE_COUNT; i++)
		items[i] = fw89_idle_widget_name(i);
	fw89_sheet(s, slot_title(row == 0), items, FW89_IDLE_COUNT, fw89_idle_get(row == 0),
	        widget_chosen);
}

static const struct fw89_screen_def widgets_def = {
        .id = "idle-widgets", .build = widgets_build, .activate = widget_activate};

static void push_widgets(fw89_app *app) {
	fw89_screen_push(app, &widgets_def, NULL);
}

static const struct fw89_screen_def status_bar_def;

enum { A_THEME, A_ICONS, A_FONTS, A_WALLPAPER, A_STATUS, A_WIDGETS, A_GRID, A_SWITCHER, A_COUNT };

static void appearance_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == A_THEME) {
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_IMAGES;
		r->label = fw89_tr("theme.title");
		r->sub = themes_summary();
		r->flags = FW89_ROW_DATA2;
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	if (i == A_ICONS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_SQUARES_FOUR;
		r->label = fw89_tr("icons.title");
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	if (i == A_FONTS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("fonts.title");
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	if (i == A_WALLPAPER) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_IMAGE;
		r->label = fw89_tr("settings.wallpaper_reset");
		return;
	}
	if (i == A_STATUS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_BATTERY_FULL;
		r->label = fw89_tr("settings.status_bar");
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	if (i == A_WIDGETS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_CLOCK;
		r->label = fw89_tr("extras.widget");
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	if (i == A_GRID) {
		toggle(r, "settings.menu_3x3", st_get(FW89_SYS_MENU_3X3));
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	r->icon = FW89_ICON_CARDS;
	r->label = fw89_tr("settings.task_switcher");
	r->sub = switcher_look(st_get(FW89_SYS_SWITCHER_LIST));
	r->tail = FW89_TAIL_NEXT;
}

static void appearance_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.appearance"));
	fw89_list(s, A_COUNT, -1, appearance_row, 0);
	back_softkeys(s, true);
}

static void appearance_activate(fw89_screen *s, unsigned row) {
	fw89_app *app = fw89_screen_app(s);
	if (row == A_THEME)
		themes_push(app);
	else if (row == A_ICONS)
		icon_packs_push(app);
	else if (row == A_FONTS)
		fonts_push(app);
	else if (row == A_WALLPAPER) {
		if (fw89_wallpaper_set(NULL) == 0)
			fw89_toast(fw89_tr("settings.wallpaper_done"), FW89_ICON_CHECK_CIRCLE);
	} else if (row == A_STATUS)
		fw89_screen_push(app, &status_bar_def, NULL);
	else if (row == A_WIDGETS)
		push_widgets(app);
	else if (row == A_GRID) {
		st_set(FW89_SYS_MENU_3X3, !st_get(FW89_SYS_MENU_3X3));
		fw89_list_set_focus(s, row);
	} else if (row == A_SWITCHER)
		fw89_screen_push(app, &switcher_def, NULL);
}

static const struct fw89_screen_def appearance_def = {
        .id = "appearance", .build = appearance_build, .activate = appearance_activate};

enum { BAR_CPU, BAR_RAM, BAR_PERCENT, BAR_COUNT };

static void status_bar_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == BAR_CPU)
		toggle(r, "settings.cpu_widget", st_get(FW89_SYS_CPU_WIDGET));
	else if (i == BAR_RAM)
		toggle(r, "settings.ram_widget", st_get(FW89_SYS_RAM_WIDGET));
	else {
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_BATTERY_FULL;
		r->label = fw89_tr("settings.percent");
		r->sub = fw89_tr(percents[st_get(FW89_SYS_BATTERY_PERCENT)]);
		r->tail = FW89_TAIL_NEXT;
	}
}

static void status_bar_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.status_bar"));
	fw89_list(s, BAR_COUNT, -1, status_bar_row, 0);
	back_softkeys(s, true);
}

static void status_bar_activate(fw89_screen *s, unsigned row) {
	if (row == BAR_PERCENT) {
		fw89_screen_push(fw89_screen_app(s), &percent_def, NULL);
		return;
	}
	int id = row == BAR_CPU ? FW89_SYS_CPU_WIDGET : FW89_SYS_RAM_WIDGET;
	st_set(id, !st_get(id));
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def status_bar_def = {
        .id = "status-bar", .build = status_bar_build, .activate = status_bar_activate};

static void display_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[12], sub[16];
	if (i == D_BRIGHTNESS) {
		slider(r, "settings.brightness", st_get(FW89_SYS_BRIGHTNESS), BRIGHTNESS_MAX, v);
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	r->icon = FW89_ICON_TIMER;
	r->label = fw89_tr("settings.backlight");
	r->sub = st_duration(sub, sizeof(sub), st_get(FW89_SYS_BACKLIGHT_S));
	r->tail = FW89_TAIL_NEXT;
}

static void display_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.display"));
	fw89_list(s, D_COUNT, -1, display_row, 0);
	back_softkeys(s, true);
}

static bool display_key(fw89_screen *s, const struct fw89_key *k) {
	if (!left_right(k) || fw89_list_focus(s) != D_BRIGHTNESS)
		return false;
	step(s, FW89_SYS_BRIGHTNESS, 1, BRIGHTNESS_MAX, k);
	return true;
}

static void display_activate(fw89_screen *s, unsigned row) {
	if (row == D_BACKLIGHT)
		fw89_screen_push(fw89_screen_app(s), &backlight_def, NULL);
}

static const struct fw89_screen_def display_def = {
        .id = "display", .build = display_build, .key = display_key, .activate = display_activate};

static void switcher_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, switcher_look(i), st_get(FW89_SYS_SWITCHER_LIST) == (int32_t)i);
}

static void switcher_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.task_switcher"));
	fw89_list(s, 2, FW89_ROW_SINGLE, switcher_row, (unsigned)st_get(FW89_SYS_SWITCHER_LIST));
	back_softkeys(s, true);
}

static void switcher_activate(fw89_screen *s, unsigned row) {
	st_set(FW89_SYS_SWITCHER_LIST, (int32_t)row);
	fw89_screen_rebuild(s);
}

static const struct fw89_screen_def switcher_def = {
        .id = "switcher", .build = switcher_build, .activate = switcher_activate};

static const int16_t backlights[] = {10, 15, 30, 60, 120, 300};
#define N_BACKLIGHTS (sizeof(backlights) / sizeof(backlights[0]))

static void backlight_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_BACKLIGHTS][16];
	radio(r, st_duration(label[i], sizeof(label[i]), backlights[i]),
	        st_get(FW89_SYS_BACKLIGHT_S) == backlights[i]);
}

static void backlight_build(fw89_screen *s) {
	unsigned focus = 0;
	for (unsigned i = 0; i < N_BACKLIGHTS; i++)
		if (backlights[i] == st_get(FW89_SYS_BACKLIGHT_S))
			focus = i;
	fw89_title(s, fw89_tr("settings.backlight"));
	fw89_list(s, N_BACKLIGHTS, FW89_ROW_SINGLE, backlight_row, focus);
	back_softkeys(s, true);
}

static void backlight_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYS_BACKLIGHT_S, backlights[row])) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def backlight_def = {
        .id = "backlight", .build = backlight_build, .activate = backlight_activate};

static void percent_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, fw89_tr(percents[i]), st_get(FW89_SYS_BATTERY_PERCENT) == (int32_t)i);
}

static void percent_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.percent"));
	fw89_list(s, N_PERCENTS, FW89_ROW_SINGLE, percent_row, (unsigned)st_get(FW89_SYS_BATTERY_PERCENT));
	back_softkeys(s, true);
}

static void percent_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYS_BATTERY_PERCENT, (int32_t)row)) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def percent_def = {
        .id = "battery-percent", .build = percent_build, .activate = percent_activate};

/* --- Language ------------------------------------------------------------------------------- */

enum {
	L_INTERFACE,
	L_ENGLISH,
	L_RUSSIAN,
	L_TAGS,
	L_LATIN1,
	L_CP1251,
	L_INPUT,
	L_T9,
	L_LEARN,
	L_DICTIONARY,
	L_COUNT
};

static void language_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	switch (i) {
		case L_INPUT:
			r->kind = FW89_ROW_SECTION;
			r->label = fw89_tr("t9.input");
			break;
		case L_T9:
			toggle(r, "t9.predict", st_get(FW89_SYS_T9));
			break;
		case L_LEARN:
			toggle(r, "t9.learn", st_get(FW89_SYS_T9_LEARN));
			break;
		case L_DICTIONARY:
			r->label = fw89_tr("t9.dictionary");
			break;
		case L_INTERFACE:
		case L_TAGS:
			r->kind = FW89_ROW_SECTION;
			r->label = fw89_tr(i == L_TAGS ? "settings.tags" : "settings.interface");
			break;
		case L_ENGLISH:
		case L_RUSSIAN:
			/* Each language in its own. */
			radio(r, i == L_ENGLISH ? "English" : "Русский",
			        st_get(FW89_SYS_LANGUAGE) == (int32_t)(i - L_ENGLISH));
			break;
		default:
			r->kind = FW89_ROW_DOUBLE;
			radio(r, fw89_tr(i == L_LATIN1 ? "settings.latin1" : "settings.cp1251"),
			        st_get(FW89_SYS_LEGACY_CP1251) == (i == L_CP1251));
			r->sub = fw89_tr(i == L_LATIN1 ? "settings.latin1_sub" : "settings.cp1251_sub");
			break;
	}
}

static void language_build(fw89_screen *s) {
	/* The SDK rebuilds this screen before st_set returns. */
	load(FW89_SYS_LANGUAGE);
	fw89_title(s, fw89_tr("settings.language"));
	unsigned count = L_COUNT;
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	count = L_INPUT;
#endif
	fw89_list(s, count, -1, language_row, L_ENGLISH + (unsigned)st_get(FW89_SYS_LANGUAGE));
	back_softkeys(s, true);
}

static void dictionary_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char word[FW89_T9_BYTES];
	if (i < 2)
		r->label = fw89_tr(i ? "t9.clear" : "t9.add");
	else if (fw89_t9_word(i - 2, word, sizeof(word)))
		r->label = word;
}

static void dictionary_build(fw89_screen *s) {
	char word[FW89_T9_BYTES];
	unsigned count = 0;
	while (fw89_t9_word(count, word, sizeof(word)))
		count++;
	fw89_title(s, fw89_tr("t9.dictionary"));
	fw89_list(s, count + 2, FW89_ROW_SINGLE, dictionary_row, 0);
	back_softkeys(s, true);
}

static bool add_word(fw89_screen *s, const char *text, const char **why) {
	(void)s;
	int ret = fw89_t9_add(text);
	if (ret)
		*why = fw89_tr(ret == -EINVAL ? "t9.invalid" : "t9.failed");
	return !ret;
}

static void delete_word(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	unsigned i = fw89_list_focus(s);
	char word[FW89_T9_BYTES];
	if (i > 1 && !fw89_t9_word(i - 2, word, sizeof(word)))
		return;
	if (fw89_t9_delete(i == 1 ? NULL : word))
		fw89_error(fw89_tr("t9.failed"));
	fw89_screen_rebuild(s);
}

static void dictionary_activate(fw89_screen *s, unsigned i) {
	if (!i) {
		struct fw89_editor_def def = {
		        .title = fw89_tr("t9.add"), .max = FW89_T9_LENGTH, .done = add_word};
		fw89_editor_push(fw89_screen_app(s), &def, NULL);
		return;
	}
	char word[FW89_T9_BYTES];
	if (i > 1 && !fw89_t9_word(i - 2, word, sizeof(word)))
		return;
	struct fw89_dialog d = {.title = fw89_tr(i == 1 ? "t9.clear_all" : "t9.delete"),
	        .name = i == 1 ? NULL : word,
	        .left = fw89_tr("ui.ok"),
	        .right = fw89_tr("ui.cancel"),
	        .done = delete_word};
	fw89_dialog_show(s, &d);
}

static const struct fw89_screen_def dictionary = {
        .id = "dictionary", .build = dictionary_build, .activate = dictionary_activate};

static void language_activate(fw89_screen *s, unsigned row) {
	if (row == L_DICTIONARY) {
		fw89_screen_push(fw89_screen_app(s), &dictionary, NULL);
		return;
	}
	if (row >= L_T9 && row <= L_LEARN) {
		int id = FW89_SYS_T9 + row - L_T9;
		if (st_set(id, !st_get(id))) {
			fw89_error(fw89_tr("t9.failed"));
		}
	}
	if (row == L_ENGLISH || row == L_RUSSIAN) {
		/* Every screen is built again in the new language. */
		st_set(FW89_SYS_LANGUAGE, row - L_ENGLISH);
		return;
	}
	if (row == L_LATIN1 || row == L_CP1251)
		st_set(FW89_SYS_LEGACY_CP1251, row == L_CP1251);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def language_def = {
        .id = "language", .build = language_build, .activate = language_activate};

/* --- Keypad lock ---------------------------------------------------------------------------- */

static const int16_t autolocks[] = {0, 30, 60, 120, 300};
#define N_AUTOLOCKS (sizeof(autolocks) / sizeof(autolocks[0]))
/* Rows: a section, the times; with a slider, a section, what closing it does, a section, its
 * sounds. */
#define K_CLOSING        (1 + N_AUTOLOCKS)
#define K_SLIDER_LOCK    (2 + N_AUTOLOCKS) /* the first enum fw89_slider_lock */
#define K_SLIDER_SECTION (K_SLIDER_LOCK + FW89_SLIDER_LOCK_ALWAYS + 1)
#define K_SLIDER_SOUNDS  (K_SLIDER_SECTION + 1)

static bool has_slider(void) {
	struct fw89_device d;
	fw89_device_info(&d);
	return d.slider;
}

static const char *autolock_text(char *buf, size_t len, int32_t s, const char *key) {
	char d[16];
	if (!s) {
		snprintf(buf, len, "%s", fw89_tr(key ? "settings.manual" : "settings.never"));
		return buf;
	}
	return st_subst(buf, len, key ? key : "settings.after", st_duration(d, sizeof(d), s));
}

static void keypad_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_AUTOLOCKS][32];
	const bool narrow = fw89_ui_size(FW89_SIZE_SCREEN_W) < 200;
	const char *const closing[] = {
	        [FW89_SLIDER_LOCK_NEVER] = "settings.closing_nothing",
	        [FW89_SLIDER_LOCK_IDLE] =
	                narrow ? "settings.closing_idle_short" : "settings.closing_idle",
	        [FW89_SLIDER_LOCK_ALWAYS] =
	                narrow ? "settings.closing_always_short" : "settings.closing_always",
	};
	if (i == 0 || i == K_CLOSING || i == K_SLIDER_SECTION) {
		r->kind = FW89_ROW_SECTION;
		r->label = fw89_tr(!i               ? "settings.lock_auto"
		                   : i == K_CLOSING ? "settings.closing_slider"
		                                    : "settings.slider");
	} else if (i >= K_SLIDER_LOCK && i < K_SLIDER_SECTION) {
		radio(r, fw89_tr(closing[i - K_SLIDER_LOCK]),
		        st_get(FW89_SYS_SLIDER_LOCK) == (int32_t)(i - K_SLIDER_LOCK));
	} else if (i == K_SLIDER_SOUNDS) {
		toggle(r, "settings.slider_sounds", st_get(FW89_SYS_SLIDER_SOUNDS));
	} else {
		radio(r, autolock_text(label[i - 1], sizeof(label[i - 1]), autolocks[i - 1], NULL),
		        st_get(FW89_SYS_AUTOLOCK_S) == autolocks[i - 1]);
	}
}

static void keypad_build(fw89_screen *s) {
	unsigned focus = 1;
	for (unsigned i = 0; i < N_AUTOLOCKS; i++)
		if (autolocks[i] == st_get(FW89_SYS_AUTOLOCK_S))
			focus = 1 + i;
	fw89_title(s, fw89_tr("settings.keypad_lock"));
	fw89_list(s, has_slider() ? K_SLIDER_SOUNDS + 1 : K_CLOSING, -1, keypad_row, focus);
	back_softkeys(s, true);
}

static void keypad_activate(fw89_screen *s, unsigned row) {
	if (row >= K_SLIDER_LOCK && row < K_SLIDER_SECTION)
		st_set(FW89_SYS_SLIDER_LOCK, (int32_t)(row - K_SLIDER_LOCK));
	else if (row == K_SLIDER_SOUNDS)
		st_set(FW89_SYS_SLIDER_SOUNDS, !st_get(FW89_SYS_SLIDER_SOUNDS));
	else if (row >= 1 && row <= N_AUTOLOCKS)
		st_set(FW89_SYS_AUTOLOCK_S, autolocks[row - 1]);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def keypad_def = {
        .id = "keypad-lock", .build = keypad_build, .activate = keypad_activate};

/* --- Storage -------------------------------------------------------------------------------- */

enum {
	M_PHONE,
	M_CARD,
	M_RESCAN,
	M_SHOTS,
#ifndef FW89_SGOLD_FULL /* its cards are read-only (doc/storage.md, "Memory card") */
	M_CARD_FORMAT,
#endif
#ifdef FW89_ERASE_DRIVES
	M_SIZES,
	M_ERASE,
	/* Only while a drive's format was cut (D125). */
	M_FORMAT_CUT,
#endif
	M_COUNT
};

static bool storage_has(unsigned item) {
#ifndef FW89_SGOLD_FULL
	if (item == M_CARD_FORMAT)
		return fw89_has_card_slot();
#endif
#ifdef FW89_ERASE_DRIVES
	if (item == M_FORMAT_CUT)
		return fw89_interrupted_drives();
#endif
	return item != M_CARD || fw89_has_card_slot();
}

/* The item of a row, or M_COUNT. */
static unsigned storage_item(unsigned row) {
	unsigned item = 0;
	while (item < M_COUNT && (!storage_has(item) || row--))
		item++;
	return item;
}

static unsigned storage_rows(void) {
	unsigned n = 0;
	while (storage_item(n) < M_COUNT)
		n++;
	return n;
}

static void storage_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	i = storage_item(i);
	static char sub[2][40];
#ifdef FW89_ERASE_DRIVES
	if (i == M_SIZES) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_ARROWS_LEFT_RIGHT;
		r->label = fw89_tr("settings.drive_resize");
		return;
	}
	if (i == M_ERASE) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.erase_drives");
		return;
	}
	if (i == M_FORMAT_CUT) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.format_cut");
		return;
	}
#endif
#ifndef FW89_SGOLD_FULL
	if (i == M_CARD_FORMAT) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.card_format");
		return;
	}
#endif
	if (i == M_RESCAN) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_MUSIC_NOTES;
		r->label = fw89_tr("settings.rescan");
		return;
	}
	if (i == M_SHOTS) {
		static char where[256];
		char chosen[256];
		fw89_screenshot_folder_chosen(chosen, sizeof(chosen));
		if (chosen[0])
			fw89_folder_display(where, sizeof(where), chosen);
		else
			snprintf(where, sizeof(where), "%s", fw89_tr("settings.default_location"));
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_FOLDER_SIMPLE;
		r->flags = FW89_ROW_DATA2;
		r->label = fw89_tr("settings.shots");
		r->sub = where;
		r->tail = FW89_TAIL_NEXT;
		return;
	}
	const char *dir = i == M_CARD ? FW89_DIR_CARD : FW89_DIR_DATA;
	uint64_t avail, total;
	r->kind = FW89_ROW_DOUBLE;
	r->flags = FW89_ROW_KV;
	r->label = fw89_tr(i == M_CARD ? "settings.card" : "settings.phone_memory");
	r->sub = st_free_text(sub[i], sizeof(sub[i]), dir);
	struct fw89_status st;
	fw89_status_get(&st);
	if ((i == M_PHONE || st.card == FW89_CARD_MOUNTED) && st_space(dir, &avail, &total))
		r->usage = (int16_t)((total - avail) * 1000 / total);
}

static void storage_destroy(fw89_screen *s) {
	(void)s;
	storage = NULL;
}

static void storage_build(fw89_screen *s) {
	storage = s;
	fw89_title(s, fw89_tr("settings.storage"));
	fw89_list(s, storage_rows(), -1, storage_row, 0);
	back_softkeys(s, true);
}

static bool shots_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)ctx;
	if (fw89_screenshot_folder_set(path)) {
		fw89_error(fw89_tr("settings.shots_failed"));
		return false;
	}
	return true;
}

/* Screenshot location (fw89_screenshot_folder): the folder picker, from the folder in use. */
static void shots_pick(fw89_app *app) {
	char at[256];
	fw89_screenshot_folder(at, sizeof(at));
	struct fw89_folder_pick def = {.title = fw89_tr("settings.shots"),
	        .start = at,
	        .reset = fw89_tr("settings.default_location"),
	        .reset_sub = fw89_tr("settings.shots_default"),
	        .new_folder = true,
	        .done = shots_chosen};
	fw89_folder_pick(app, &def, NULL);
}

#ifndef FW89_SGOLD_FULL
#define FORMAT_ASK_MS 300

static fw89_timer *format_timer; /* while the card is formatted */

static void format_failed(int err) {
	fw89_error(fw89_tr(err == -ENODEV                     ? "settings.no_card"
	                   : err == -EROFS                    ? "settings.card_format_protected"
	                   : err == -EBUSY || err == -ETXTBSY ? "settings.card_format_busy"
	                                                      : "settings.card_format_failed"));
}

static void format_tick(void *ctx) {
	struct fw89_card_format f;
	(void)ctx;
	fw89_card_format_get(&f);
	if (f.busy) {
		if (storage)
			fw89_progress_update(
			        storage, fw89_tr("settings.card_format_wait"), NULL, f.percent, NULL);
		return;
	}
	fw89_timer_stop(format_timer);
	format_timer = NULL;
	if (storage)
		fw89_progress_close(storage);
	if (f.error)
		format_failed(f.error);
	else
		fw89_toast(fw89_tr("settings.card_formatted"), FW89_ICON_CHECK_CIRCLE);
}

static void format_show(fw89_screen *s) {
	fw89_progress_show(s, FW89_ICON_WARNING, fw89_tr("settings.card_formatting"), NULL);
	if (!format_timer)
		format_timer = fw89_timer_start(fw89_screen_app(s), FORMAT_ASK_MS, true, format_tick, NULL);
	format_tick(NULL);
}

static void format_answer(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	int err = fw89_card_format();
	if (err)
		format_failed(err);
	else
		format_show(s);
}

static void card_format(fw89_screen *s) {
	struct fw89_card_format f;
	fw89_card_format_get(&f);
	if (f.busy) {
		format_show(s);
		return;
	}
	struct fw89_status st;
	fw89_status_get(&st);
	if (st.card == FW89_CARD_NONE) {
		format_failed(-ENODEV);
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_TONE_DANGER,
	        .title = fw89_tr("settings.card_format_title"),
	        .text = fw89_tr("settings.card_format_text"),
	        .left = fw89_tr("settings.cut_format"),
	        .right = fw89_tr("ui.cancel"),
	        .done = format_answer};
	fw89_dialog_show(s, &d);
}
#endif

static void storage_activate(fw89_screen *s, unsigned row) {
	row = storage_item(row);
#ifndef FW89_SGOLD_FULL
	if (row == M_CARD_FORMAT) {
		card_format(s);
		return;
	}
#endif
	if (row == M_SHOTS) {
		shots_pick(fw89_screen_app(s));
		return;
	}
#ifdef FW89_ERASE_DRIVES
	if (row == M_SIZES) {
		fw89_app_start("storage-sizes", NULL);
		return;
	}
	if (row == M_ERASE) {
		fw89_app_start("storage-setup", NULL);
		return;
	}
	if (row == M_FORMAT_CUT) {
		fw89_app_start("storage-format", NULL);
		return;
	}
#endif
	if (row != M_RESCAN)
		return;
	if (fw89_media_rescan() == 0)
		fw89_toast(fw89_tr("settings.rescanning"), FW89_ICON_MUSIC_NOTES);
	else
		fw89_error(fw89_tr("settings.rescan_failed"));
}

static const struct fw89_screen_def storage_def = {
        .id = "storage", .build = storage_build, .activate = storage_activate,
        .destroy = storage_destroy};

/* --- Processor ----------------------------------------------------------------------------- */

static const char *mhz_text(char *buf, size_t len, const char *key, int32_t mhz) {
	char n[12];
	snprintf(n, sizeof(n), "%ld", (long)mhz);
	return st_subst(buf, len, key, n);
}

static void processor_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_CPU_CAPS][40];
	if (i == 0) {
		r->kind = FW89_ROW_SECTION;
		r->label = fw89_tr("settings.cpu_max");
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	/* 52 MHz only where the work allows: the SIM, calls and data lift it to 104 (D70). The narrow
	   screen has no room for "(best effort)" on the label: its second line says it. */
	const bool best = cpu_caps[i - 1] == 52;
	const bool narrow = fw89_ui_size(FW89_SIZE_SCREEN_W) < 200;
	const char *key = best && !narrow ? "settings.mhz_best" : "settings.mhz";
#ifdef FW89_SGOLD_FULL
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_top", "settings.cpu_default",
	        "settings.cpu_saving", "settings.cpu_slowest"};
#else
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_fastest", "settings.cpu_saving",
	        "settings.cpu_slowest"};
#endif
	r->sub = fw89_tr(best && narrow ? "settings.cpu_best_slowest" : subs[i - 1]);
	radio(r, mhz_text(label[i - 1], sizeof(label[i - 1]), key, cpu_caps[i - 1]),
	        st_get(FW89_SYS_CPU_MAX_MHZ) == cpu_caps[i - 1]);
}

static void processor_build(fw89_screen *s) {
	unsigned focus = 1;
	for (unsigned i = 0; i < N_CPU_CAPS; i++)
		if (cpu_caps[i] == st_get(FW89_SYS_CPU_MAX_MHZ))
			focus = 1 + i;
	fw89_title(s, fw89_tr("settings.processor"));
	fw89_list(s, 1 + N_CPU_CAPS, -1, processor_row, focus);
	back_softkeys(s, true);
}

static void processor_apply(fw89_screen *s, unsigned row) {
	if (row < 1 || row > N_CPU_CAPS)
		return;
	int32_t mhz = cpu_caps[row - 1];
	if (st_set(FW89_SYS_CPU_MAX_MHZ, mhz) < 0) {
		/* Saving the preference can fail after a successful clock change. */
		if (st_get(FW89_SYS_CPU_MAX_MHZ) != mhz) {
			fw89_error(fw89_tr("settings.cpu_failed"));
			fw89_screen_rebuild(s);
			return;
		}
	}
	fw89_list_set_focus(s, row);
}

static void processor_activate(fw89_screen *s, unsigned row) {
	processor_apply(s, row);
}

static const struct fw89_screen_def processor_def = {
        .id = "processor", .build = processor_build, .activate = processor_activate};

/* --- The list ------------------------------------------------------------------------------- */

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define CABLE_IMAGE 1
#else
#define CABLE_IMAGE 0
#endif

static const struct fw89_screen_def keyboard_def;

enum {
	R_BLUETOOTH,
	R_APPEARANCE,
	R_DISPLAY,
	R_SOUND,
	R_APPS,
	R_STORAGE,
	R_KEYBOARD,
	R_PROCESSOR,
	R_DATETIME,
	R_LANGUAGE,
#ifndef FW89_SGOLD_FULL
	R_PHONE,
#endif
	R_RESET,
	R_COUNT
};

static const struct {
	uint16_t icon;
	const char *label;
	const struct fw89_screen_def *def;
} rows[R_COUNT] = {
        [R_BLUETOOTH] = {FW89_ICON_BLUETOOTH, "settings.bluetooth", NULL},
        [R_APPEARANCE] = {FW89_ICON_IMAGES, "settings.appearance", &appearance_def},
        [R_DISPLAY] = {FW89_ICON_SUN, "settings.display", &display_def},
        [R_SOUND] = {FW89_ICON_SPEAKER_HIGH, "settings.sound", &sound_def},
        [R_APPS] = {FW89_ICON_SQUARES_FOUR, "settings.apps", NULL},
        [R_STORAGE] = {FW89_ICON_FOLDER_SIMPLE, "settings.storage", &storage_def},
        [R_KEYBOARD] = {FW89_ICON_KEYBOARD, "settings.keyboard", &keyboard_def},
        [R_PROCESSOR] = {FW89_ICON_LIGHTNING, "settings.processor", &processor_def},
        [R_DATETIME] = {FW89_ICON_CLOCK, "settings.date_time", NULL},
        [R_LANGUAGE] = {FW89_ICON_GLOBE, "settings.language", &language_def},
#ifndef FW89_SGOLD_FULL
        [R_PHONE] = {FW89_ICON_SIM_CARD, "phone.name", NULL},
#endif
        [R_RESET] = {FW89_ICON_WARNING, "settings.reset", NULL},
};

/* The cable image has fixed backlight and lock settings. */
#if CABLE_IMAGE
static const uint8_t s66_rows[] = {
        R_APPEARANCE, R_STORAGE, R_KEYBOARD, R_PROCESSOR, R_DATETIME, R_LANGUAGE};
#define ROOT_COUNT (sizeof(s66_rows) / sizeof(s66_rows[0]))
static unsigned root_item(unsigned row) {
	return s66_rows[row];
}
#else
static unsigned root_first(void) {
	return fw89_bluetooth_supported() ? R_BLUETOOTH : R_APPEARANCE;
}
#define ROOT_COUNT (R_COUNT - root_first())
static unsigned root_item(unsigned row) {
	return row + root_first();
}
#endif

/* "Music · Files" */
static const char *softkeys_text(void) {
	static char text[2 * FW89_TARGET_NAME_MAX + 4];
	char left[FW89_TARGET_NAME_MAX], right[FW89_TARGET_NAME_MAX];
	fw89_place_label(FW89_PLACE_SOFT_LEFT, left, sizeof(left));
	fw89_place_label(FW89_PLACE_SOFT_RIGHT, right, sizeof(right));
	snprintf(text, sizeof(text), "%s · %s", left[0] ? left : fw89_tr("mainmenu.empty"),
	        right[0] ? right : fw89_tr("mainmenu.empty"));
	return text;
}

enum { K_LOCK, K_SHORTCUTS, K_KEYS, K_COUNT };

static void keyboard_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char lock[48];
	i += CABLE_IMAGE;
	if (i == K_LOCK) {
		r->icon = FW89_ICON_LOCK_SIMPLE;
		r->label = fw89_tr("settings.keypad_lock");
		autolock_text(lock, sizeof(lock), st_get(FW89_SYS_AUTOLOCK_S), "settings.auto_after");
		r->sub = lock;
	} else if (i == K_SHORTCUTS) {
		r->icon = FW89_ICON_KEYBOARD;
		r->label = fw89_tr("shortcuts.name");
		r->sub = softkeys_text();
		r->flags = FW89_ROW_DATA2;
	} else {
		r->icon = FW89_ICON_KEY_PRESS;
		r->label = fw89_tr("keys.name");
		r->sub = fw89_tr("keys.sub");
	}
}

static void keyboard_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.keyboard"));
	fw89_list(s, K_COUNT - CABLE_IMAGE, FW89_ROW_DOUBLE, keyboard_row, 0);
	fw89_list_digits(s, true);
	back_softkeys(s, true);
}

static void keyboard_activate(fw89_screen *s, unsigned row) {
	row += CABLE_IMAGE;
	if (row == K_LOCK)
		fw89_screen_push(fw89_screen_app(s), &keypad_def, NULL);
	else if (row == K_SHORTCUTS)
		fw89_app_start("shortcuts", NULL);
	else
		keys_push(fw89_screen_app(s));
}

static const struct fw89_screen_def keyboard_def = {
        .id = "keyboard", .build = keyboard_build, .activate = keyboard_activate};

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	i = root_item(i);
	static char sub[R_COUNT][48];
	char *b = sub[i];
	size_t n = sizeof(sub[i]);
	char d[16];
	r->icon = rows[i].icon;
	r->label = fw89_tr(rows[i].label);
	switch (i) {
		case R_SOUND:
			snprintf(b, n, "%s %ld · %s %ld", fw89_tr("settings.media"),
			        (long)st_get(FW89_SYS_VOLUME), fw89_tr("settings.tones"),
			        (long)st_get(FW89_SYS_KEY_TONES));
			break;
		case R_APPEARANCE:
			r->sub = themes_summary();
			r->flags = FW89_ROW_DATA2;
			return;
		case R_DISPLAY:
			snprintf(b, n, "%s %ld · %s", fw89_tr("settings.brightness"),
			        (long)st_get(FW89_SYS_BRIGHTNESS),
			        st_duration(d, sizeof(d), st_get(FW89_SYS_BACKLIGHT_S)));
			break;
		case R_DATETIME:
			datetime_now_text(b, n);
			break;
		case R_LANGUAGE:
			snprintf(b, n, "%s", fw89_tr("meta.name"));
			break;
		case R_KEYBOARD:
			r->sub = fw89_tr("shortcuts.name");
			return;
		case R_STORAGE:
			st_free_text(b, n, FW89_DIR_DATA);
			break;
		case R_PROCESSOR:
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
			mhz_text(b, n, "settings.mhz", st_get(FW89_SYS_CPU_MAX_MHZ));
#else
			mhz_text(b, n, "settings.cpu_up_to", st_get(FW89_SYS_CPU_MAX_MHZ));
#endif
			break;
#ifndef FW89_SGOLD_FULL
		case R_PHONE:
			snprintf(b, n, "%s", phone_summary());
			break;
#endif
		case R_BLUETOOTH: {
			bt_summary(b, n);
			break;
		}
		case R_RESET:
			snprintf(b, n, "%s", fw89_tr("settings.reset_sub"));
			break;
		case R_APPS: {
			int packages = fw89_store_packages(NULL);
			if (fw89_store_available()) {
				snprintf(b, n, "%d %s", packages > 0 ? packages : 0, fw89_tr("settings.apps_installed"));
			} else if (packages > 0) {
				snprintf(b, n, "%d %s", packages, fw89_tr("apps.in_memory"));
			} else {
				snprintf(b, n, "%s", fw89_tr("settings.apps_none"));
			}
			break;
		}
	}
	r->sub = b;
}

static void list_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.name"));
	fw89_list(s, ROOT_COUNT, FW89_ROW_DOUBLE, list_row, 0);
	fw89_list_digits(s, true);
	back_softkeys(s, true);
}

static void load_all(void);

static void reset_done(fw89_screen *s, bool left) {
	if (!left)
		return;
	/* The wallpaper is a setting too; the picture it came from stays. */
	int ret = fw89_sys_reset();
	if (fw89_wallpaper_set(NULL) < 0 && !ret)
		ret = -1;
	load_all();
	if (ret)
		fw89_error(fw89_tr("settings.reset_failed"));
	else
		fw89_toast(fw89_tr("settings.reset_done"), FW89_ICON_CHECK_CIRCLE);
	fw89_screen_rebuild(s);
}

static void list_activate(fw89_screen *s, unsigned row) {
	row = root_item(row);
	fw89_app *app = fw89_screen_app(s);
	if (rows[row].def) {
		fw89_screen_push(app, rows[row].def, NULL);
	} else if (row == R_DATETIME) {
		datetime_push(app);
	} else if (row == R_APPS) {
		fw89_app_start("apps", "manage");
#ifndef FW89_SGOLD_FULL
	} else if (row == R_PHONE) {
		phone_push(app);
#endif
	} else if (row == R_BLUETOOTH) {
		bt_push(app);
	} else if (row == R_RESET) {
		struct fw89_dialog d = {
		        .icon = FW89_ICON_WARNING,
		        .tone = FW89_TONE_WARN,
		        .title = fw89_tr("settings.reset_title"),
		        .text = fw89_tr("settings.reset_text"),
		        .left = fw89_tr("settings.reset_ok"),
		        .right = fw89_tr("ui.cancel"),
		        .done = reset_done,
		};
		fw89_dialog_show(s, &d);
	}
}

static const struct fw89_screen_def list_def = {
        .id = "settings", .build = list_build, .activate = list_activate};

/* --- The app -------------------------------------------------------------------------------- */

static void load_all(void) {
	for (int id = 1; id < SYS_COUNT; id++)
		load(id);
}

/* Back in front: the volume keys or another app may have changed something. */
static void settings_resume(fw89_app *app) {
	load_all();
	bt_resume(app);
}

static int settings_create(fw89_app *app) {
#ifndef FW89_SGOLD_FULL
	format_timer = NULL;
#endif
	load_all();
	fw89_subscribe(app,
	        FW89_EV_MASK(FW89_EV_SETTING) | FW89_EV_MASK(FW89_EV_CARD) | FW89_EV_MASK(FW89_EV_TELEPHONY) |
	                FW89_EV_MASK(FW89_EV_SIM_CODE),
	        on_event, NULL);
#ifndef FW89_SGOLD_FULL
	phone_start(app);
#endif
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void push_sound(fw89_app *app) {
	fw89_screen_push(app, &sound_def, NULL);
}
static void push_normal(fw89_app *app) {
	profile_edit_push(app, FW89_PROFILE_NORMAL);
}
static void push_meeting(fw89_app *app) {
	profile_edit_push(app, FW89_PROFILE_MEETING);
}
static void push_outdoors(fw89_app *app) {
	profile_edit_push(app, FW89_PROFILE_OUTDOORS);
}
static void push_silent(fw89_app *app) {
	profile_edit_push(app, FW89_PROFILE_SILENT);
}
static void push_call_tone(fw89_app *app) {
	fw89_ringtone_pick(app, 0);
}
static void push_message_tone(fw89_app *app) {
	fw89_ringtone_pick(app, 1);
}
static void push_equalizer(fw89_app *app) {
	fw89_screen_push(app, &eq_def, NULL);
}
static void push_display(fw89_app *app) {
	fw89_screen_push(app, &display_def, NULL);
}
static void push_backlight(fw89_app *app) {
	fw89_screen_push(app, &backlight_def, NULL);
}
static void push_appearance(fw89_app *app) {
	fw89_screen_push(app, &appearance_def, NULL);
}
static void push_status_bar(fw89_app *app) {
	fw89_screen_push(app, &status_bar_def, NULL);
}
static void push_switcher(fw89_app *app) {
	fw89_screen_push(app, &switcher_def, NULL);
}
static void push_app_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_APPS);
}
static void push_system_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_SYSTEM);
}
static void push_status_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_STATUS);
}
static void push_date(fw89_app *app) {
	datetime_edit_push(app, true);
}
static void push_time(fw89_app *app) {
	datetime_edit_push(app, false);
}
static void push_language(fw89_app *app) {
	fw89_screen_push(app, &language_def, NULL);
}
static void push_dictionary(fw89_app *app) {
	fw89_screen_push(app, &dictionary, NULL);
}
static void push_keyboard(fw89_app *app) {
	fw89_screen_push(app, &keyboard_def, NULL);
}
static void push_keypad(fw89_app *app) {
	fw89_screen_push(app, &keypad_def, NULL);
}
static void push_storage(fw89_app *app) {
	fw89_screen_push(app, &storage_def, NULL);
}
static void push_processor(fw89_app *app) {
	fw89_screen_push(app, &processor_def, NULL);
}

/* The pages of fw89_settings_page_at() that are Settings' own. */
static const struct {
	const char *id;
	void (*push)(fw89_app *app);
} pages[] = {
        {"sound", push_sound},
        {"sound/profile", profiles_push},
        {"sound/profile/normal", push_normal},
        {"sound/profile/meeting", push_meeting},
        {"sound/profile/outdoors", push_outdoors},
        {"sound/profile/silent", push_silent},
        {"sound/call", push_call_tone},
        {"sound/message", push_message_tone},
        {"sound/equalizer", push_equalizer},
        {"display", push_display},
        {"display/backlight", push_backlight},
        {"appearance", push_appearance},
        {"appearance/status-bar", push_status_bar},
        {"appearance/switcher", push_switcher},
        {"appearance/widgets", push_widgets},
        {"appearance/theme", themes_push},
        {"appearance/icons", icon_packs_push},
        {"appearance/fonts", fonts_push},
        {"appearance/icons/apps", push_app_icons},
        {"appearance/icons/system", push_system_icons},
        {"appearance/icons/status", push_status_icons},
        {"time", datetime_push},
        {"time/date", push_date},
        {"time/time", push_time},
        {"time/zone", datetime_zone_push},
        {"language", push_language},
        {"language/dictionary", push_dictionary},
        {"keyboard", push_keyboard},
        {"keyboard/lock", push_keypad},
        {"keyboard/keys", keys_push},
        {"storage", push_storage},
        {"storage/screenshots", shots_pick},
        {"processor", push_processor},
#ifndef FW89_SGOLD_FULL
        {"phone", phone_push},
        {"phone/network", network_push},
        {"phone/access", access_push},
        {"phone/codes", phone_codes_push},
        {"phone/fixed", phone_fixed_push},
#endif
        {"bluetooth", bt_push},
        {"bluetooth/phone", bt_phone_push},
        /* Direct page: requests from older clients. */
        {"display/appearance", push_appearance},
        {"display/status-bar", push_status_bar},
        {"switcher", push_switcher},
        {"display/widgets", push_widgets},
        {"display/appearance/theme", themes_push},
        {"display/appearance/icons", icon_packs_push},
        {"display/appearance/fonts", fonts_push},
        {"display/appearance/icons/apps", push_app_icons},
        {"display/appearance/icons/system", push_system_icons},
        {"display/appearance/icons/status", push_status_icons},
        {"lock", push_keypad},
        {"keys", keys_push},
};

static void open_page(fw89_app *app, const char *id) {
	for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		if (!strcmp(pages[i].id, id))
			pages[i].push(app);
}

/* "page:ID" opens a page (fw89_settings_page_at), "theme:PATH" installs a colour scheme's file, "icons:PATH" an icon pack's, "bt..." is
   Bluetooth's. */
static void settings_open(fw89_app *app, const char *arg) {
	if (!strncmp(arg, "page:", 5))
		open_page(app, arg + 5);
	else if (!strncmp(arg, "theme:", 6))
		themes_import(app, arg + 6);
	else if (!strncmp(arg, "font:", 5))
		fonts_import(app, arg + 5);
	else if (!strncmp(arg, "icons:", 6))
		icon_packs_import(app, arg + 6);
	else
		bt_open(app, arg);
}

/* fw89 settings open ARG: as an app opens it. */
static int settings_command(fw89_app *app, int argc, char *argv[]) {
	if (argc != 2 || strcmp(argv[0], "open"))
		return -EINVAL;
	settings_open(app, argv[1]);
	return 0;
}

const struct fw89_app_def fw89_app_settings = {
        .id = "settings",
        .name = "settings.name",
        .status = "settings.status",
        .icon = FW89_ICON_GEAR_SIX,
        .create = settings_create,
        .resume = settings_resume,
        .pause = bt_pause,
        .open = settings_open,
        .command = settings_command,
};
