/* SPDX-License-Identifier: MIT */
/*
 * Settings (doc/ui/README.md, "Settings"): sound, display, date and time (datetime.c), language,
 * keypad lock, storage, reset, About and Bluetooth. Bluetooth reflects the live controller.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#include <fw89/bluetooth.h>

#include "settings.h"

/* --- Values --------------------------------------------------------------------------------- */

#define SYS_COUNT (FW89_SYS_RAM_WIDGET + 1)

/* The running clock's caps (D65), fastest first. */
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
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
        [FW89_SYS_SLIDER_LOCK] = 1,
        [FW89_SYS_CPU_WIDGET] = 0,
        [FW89_SYS_CPU_MAX_MHZ] = CPU_DEFAULT_MHZ,
        [FW89_SYS_RAM_WIDGET] = 0,
};
static bool setting; /* inside st_set: its own FW89_EV_SETTING needs no reading back */

static void load(int id) {
	int32_t v;
	if (fw89_sys_get(id, &v) == 0)
		vals[id] = v;
}

int32_t st_get(int id) {
	return id > 0 && id < SYS_COUNT ? vals[id] : 0;
}

int st_set(int id, int32_t value) {
	setting = true;
	int ret = fw89_sys_set(id, value);
	setting = false;
	vals[id] = value;
	return ret;
}

static void on_event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type == FW89_EV_SETTING && !setting && ev->u.setting.id < SYS_COUNT)
		load(ev->u.setting.id);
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
	struct statvfs v;
	if (statvfs(dir, &v) != 0 || !v.f_blocks)
		return false;
	*avail = (uint64_t)v.f_bavail * v.f_frsize;
	*total = (uint64_t)v.f_blocks * v.f_frsize;
	return true;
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
	static char v[2][12];
	switch (i) {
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
	if (!left_right(k) || f > S_TONES)
		return false;
	step(s, f == S_MEDIA ? FW89_SYS_VOLUME : FW89_SYS_KEY_TONES, 0, FW89_VOLUME_MAX, k);
	if (f == S_TONES)
		fw89_audio_beep(FW89_BEEP_KEY);
	return true;
}

static void sound_activate(fw89_screen *s, unsigned row) {
	if (row == S_CLICKS)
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
	st_set(FW89_SYS_EQ, eqs[row]);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def eq_def = {
        .id = "equalizer", .build = eq_build, .activate = eq_activate};

/* --- Display -------------------------------------------------------------------------------- */

enum {
	D_BRIGHTNESS,
	D_BACKLIGHT,
	D_WALLPAPER,
	D_CPU,
	D_RAM,
	D_COUNT
};

/* The S66 cable image has one backlight setting and a fixed key idle
 * timer. Keep the software-only display options, in their usual order. */
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define D_FIRST D_WALLPAPER
#else
#define D_FIRST D_BRIGHTNESS
#endif

#define BRIGHTNESS_MAX 5

static const struct fw89_screen_def backlight_def;

static void display_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[12], sub[16];
	i += D_FIRST;
	if (i == D_BRIGHTNESS) {
		slider(r, "settings.brightness", st_get(FW89_SYS_BRIGHTNESS), BRIGHTNESS_MAX, v);
		return;
	}
	if (i == D_WALLPAPER) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_IMAGE;
		r->label = fw89_tr("settings.wallpaper_reset");
		return;
	}
	if (i == D_RAM) {
		toggle(r, "settings.ram_widget", st_get(FW89_SYS_RAM_WIDGET));
		return;
	}
	if (i == D_CPU) {
		toggle(r, "settings.cpu_widget", st_get(FW89_SYS_CPU_WIDGET));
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
	fw89_list(s, D_COUNT - D_FIRST, -1, display_row, 0);
	back_softkeys(s, false);
}

static bool display_key(fw89_screen *s, const struct fw89_key *k) {
	if (!left_right(k) || fw89_list_focus(s) + D_FIRST != D_BRIGHTNESS)
		return false;
	step(s, FW89_SYS_BRIGHTNESS, 1, BRIGHTNESS_MAX, k);
	return true;
}

static void display_activate(fw89_screen *s, unsigned row) {
	row += D_FIRST;
	if (row == D_BACKLIGHT)
		fw89_screen_push(fw89_screen_app(s), &backlight_def, NULL);
	else if (row == D_WALLPAPER && fw89_wallpaper_set(NULL) == 0)
		fw89_toast(fw89_tr("settings.wallpaper_done"), FW89_ICON_CHECK_CIRCLE);
	else if (row == D_CPU || row == D_RAM) {
		int id = row == D_CPU ? FW89_SYS_CPU_WIDGET : FW89_SYS_RAM_WIDGET;
		st_set(id, !st_get(id));
		fw89_list_set_focus(s, row - D_FIRST);
	}
}

static const struct fw89_screen_def display_def = {
        .id = "display", .build = display_build, .key = display_key, .activate = display_activate};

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
	st_set(FW89_SYS_BACKLIGHT_S, backlights[row]);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def backlight_def = {
        .id = "backlight", .build = backlight_build, .activate = backlight_activate};

/* --- Language ------------------------------------------------------------------------------- */

enum {
	L_INTERFACE,
	L_ENGLISH,
	L_RUSSIAN,
	L_TAGS,
	L_LATIN1,
	L_CP1251,
	L_COUNT
};

static void language_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	switch (i) {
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
	fw89_title(s, fw89_tr("settings.language"));
	fw89_list(s, L_COUNT, -1, language_row, L_ENGLISH + (unsigned)st_get(FW89_SYS_LANGUAGE));
	back_softkeys(s, true);
}

static void language_activate(fw89_screen *s, unsigned row) {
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
/* Rows: a section, the times; with a slider, a section and its toggle. */
#define K_SLIDER_SECTION (1 + N_AUTOLOCKS)
#define K_SLIDER_LOCK    (2 + N_AUTOLOCKS)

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
	static char label[N_AUTOLOCKS][24];
	if (i == 0 || i == K_SLIDER_SECTION) {
		r->kind = FW89_ROW_SECTION;
		r->label = fw89_tr(i ? "settings.slider" : "settings.lock_auto");
	} else if (i == K_SLIDER_LOCK) {
		toggle(r, "settings.lock_on_close", st_get(FW89_SYS_SLIDER_LOCK));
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
	fw89_list(s, has_slider() ? K_SLIDER_LOCK + 1 : K_SLIDER_SECTION, -1, keypad_row, focus);
	back_softkeys(s, true);
}

static void keypad_activate(fw89_screen *s, unsigned row) {
	if (row == K_SLIDER_LOCK)
		st_set(FW89_SYS_SLIDER_LOCK, !st_get(FW89_SYS_SLIDER_LOCK));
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
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	M_ERASE,
#endif
	M_COUNT
};

static void storage_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	if (i >= M_CARD && !fw89_has_card_slot())
		i++;
	(void)s;
	static char sub[2][40];
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	if (i == M_ERASE) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.erase_drives");
		return;
	}
#endif
	if (i == M_RESCAN) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_MUSIC_NOTES;
		r->label = fw89_tr("settings.rescan");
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

static void storage_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("settings.storage"));
	fw89_list(s, fw89_has_card_slot() ? M_COUNT : M_COUNT - 1, -1, storage_row, 0);
	back_softkeys(s, false);
}

static void storage_activate(fw89_screen *s, unsigned row) {
	if (row >= M_CARD && !fw89_has_card_slot())
		row++;
	(void)s;
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	if (row == M_ERASE) {
		fw89_app_start("storage-setup", NULL);
		return;
	}
#endif
	if (row != M_RESCAN)
		return;
	if (fw89_media_rescan() == 0)
		fw89_toast(fw89_tr("settings.rescanning"), FW89_ICON_MUSIC_NOTES);
	else
		fw89_toast(fw89_tr("settings.rescan_failed"), FW89_ICON_WARNING);
}

static const struct fw89_screen_def storage_def = {
        .id = "storage", .build = storage_build, .activate = storage_activate};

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
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	r->kind = FW89_ROW_SINGLE;
	const char *key = "settings.mhz";
#else
	r->kind = FW89_ROW_DOUBLE;
	/* 52 MHz only where the work allows: the SIM, calls and data lift it to 104 (D70). The narrow
	   screen has no room for "(best effort)" on the label: its second line says it. */
	const bool best = cpu_caps[i - 1] == 52;
	const bool narrow = fw89_ui_size(FW89_SIZE_SCREEN_W) < 200;
	const char *key = best && !narrow ? "settings.mhz_best" : "settings.mhz";
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_fastest", "settings.cpu_saving",
	        "settings.cpu_slowest"};
	r->sub = fw89_tr(best && narrow ? "settings.cpu_best_slowest" : subs[i - 1]);
#endif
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
		load(FW89_SYS_CPU_MAX_MHZ);
		if (st_get(FW89_SYS_CPU_MAX_MHZ) != mhz) {
			fw89_toast(fw89_tr("settings.cpu_failed"), FW89_ICON_WARNING);
			fw89_screen_rebuild(s);
			return;
		}
	}
	fw89_list_set_focus(s, row);
}

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
static void confirm_fast(fw89_screen *s, bool left) {
	if (left)
		processor_apply(s, 1);
}
#endif

static void processor_activate(fw89_screen *s, unsigned row) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	if (row == 1) {
		struct fw89_dialog d = {
		        .icon = FW89_ICON_WARNING,
		        .tone = FW89_TONE_WARN,
		        .title = fw89_tr("settings.overclock"),
		        .text = fw89_tr("settings.overclock_risk"),
		        .left = fw89_tr("settings.overclock_try"),
		        .right = fw89_tr("ui.cancel"),
		        .done = confirm_fast,
		};
		fw89_dialog_show(s, &d);
		return;
	}
#endif
	processor_apply(s, row);
}

static const struct fw89_screen_def processor_def = {
        .id = "processor", .build = processor_build, .activate = processor_activate};

/* --- Bluetooth ------------------------------------------------------------------------------ */

struct bt_screen {
	struct fw89_bluetooth_status status;
	fw89_timer *poll;
	bool searched;
};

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

static bool bt_busy(enum fw89_bt_state state) {
	return state == FW89_BT_STARTING || state == FW89_BT_STOPPING || state == FW89_BT_SCANNING;
}

static void bt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct bt_screen *bt = fw89_screen_ctx(s);
	const struct fw89_bluetooth_status *st = &bt->status;
	if (i == 0) {
		toggle(r, "settings.bluetooth",
		        st->state == FW89_BT_READY || st->state == FW89_BT_SCANNING);
		r->sub = bt_state(st->state == FW89_BT_SCANNING ? FW89_BT_READY : st->state);
		if (st->state == FW89_BT_STARTING || st->state == FW89_BT_STOPPING)
			r->flags = FW89_ROW_DIM;
	} else if (i == 1) {
		r->label = fw89_tr("settings.bt_search");
		if (st->state == FW89_BT_SCANNING) {
			r->sub = bt_state(st->state);
			r->flags = FW89_ROW_DIM;
		} else if (st->error) {
			r->sub = fw89_tr("settings.bt_failed");
		} else if (bt->searched && !st->count) {
			r->sub = fw89_tr("settings.bt_empty");
		} else {
			r->sub = fw89_tr("settings.bt_nearby");
		}
	} else if (i == 2) {
		r->label = fw89_tr("settings.bt_address");
		r->sub = st->address;
		r->flags = FW89_ROW_DATA2;
	} else {
		const struct fw89_bt_device *d = &st->devices[i - 3];
		r->icon = FW89_ICON_DEVICE_MOBILE;
		r->label = d->name[0] ? d->name : fw89_tr("settings.unknown");
		r->sub = d->address;
		r->flags = FW89_ROW_DATA | FW89_ROW_DATA2;
	}
}

static void bt_poll(void *ctx);

static void bt_build(fw89_screen *s) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	fw89_bluetooth_status(&bt->status);
	enum fw89_bt_state state = bt->status.state;
	if (state == FW89_BT_SCANNING)
		bt->searched = true;
	if (bt_busy(state)) {
		if (!bt->poll)
			bt->poll = fw89_timer_start(fw89_screen_app(s), 400, true, bt_poll, s);
	} else {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	bool on = state == FW89_BT_READY || state == FW89_BT_SCANNING;
	fw89_title(s, fw89_tr("settings.bluetooth"));
	fw89_list(s, on ? 3 + bt->status.count : 1, FW89_ROW_DOUBLE, bt_row, 0);
	back_softkeys(s, state != FW89_BT_STARTING && state != FW89_BT_STOPPING);
}

static void bt_poll(void *ctx) {
	fw89_screen *s = ctx;
	struct bt_screen *bt = fw89_screen_ctx(s);
	struct fw89_bluetooth_status next = {0};
	fw89_bluetooth_status(&next);
	if (!bt_busy(next.state)) {
		fw89_timer_stop(bt->poll);
		bt->poll = NULL;
	}
	if (memcmp(&bt->status, &next, sizeof(next)))
		fw89_screen_rebuild(s);
}

static void bt_activate(fw89_screen *s, unsigned row) {
	struct bt_screen *bt = fw89_screen_ctx(s);
	enum fw89_bt_state state = bt->status.state;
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
	} else if (row == 1 && state == FW89_BT_READY) {
		ret = fw89_bluetooth_discover();
		if (!ret)
			bt->searched = true;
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
	free(bt);
}

static const struct fw89_screen_def bt_def = {
        .id = "bluetooth", .build = bt_build, .activate = bt_activate, .destroy = bt_destroy};

/* --- The list ------------------------------------------------------------------------------- */

enum {
	R_SOUND,
	R_DISPLAY,
	R_DATETIME,
	R_LANGUAGE,
	R_KEYPAD,
	R_STORAGE,
	R_PROCESSOR,
	R_RESET,
	R_ABOUT,
	R_BLUETOOTH,
	R_COUNT
};

static const struct {
	uint16_t icon;
	const char *label;
	const struct fw89_screen_def *def;
} rows[R_COUNT] = {
        [R_SOUND] = {FW89_ICON_SPEAKER_HIGH, "settings.sound", &sound_def},
        [R_DISPLAY] = {FW89_ICON_SUN, "settings.display", &display_def},
        [R_DATETIME] = {FW89_ICON_CLOCK, "settings.date_time", NULL},
        [R_LANGUAGE] = {FW89_ICON_GLOBE, "settings.language", &language_def},
        [R_KEYPAD] = {FW89_ICON_LOCK_SIMPLE, "settings.keypad_lock", &keypad_def},
        [R_STORAGE] = {FW89_ICON_FOLDER_SIMPLE, "settings.storage", &storage_def},
        [R_PROCESSOR] = {FW89_ICON_LIGHTNING, "settings.processor", &processor_def},
        [R_RESET] = {FW89_ICON_WARNING, "settings.reset", NULL},
        [R_ABOUT] = {FW89_ICON_INFO, "settings.about", NULL},
        [R_BLUETOOTH] = {FW89_ICON_DEVICE_MOBILE, "settings.bluetooth", NULL},
};

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
static const uint8_t s66_rows[] = {R_DISPLAY, R_LANGUAGE, R_STORAGE, R_PROCESSOR, R_ABOUT};
#define ROOT_COUNT (sizeof(s66_rows) / sizeof(s66_rows[0]))
#else
#define ROOT_COUNT (fw89_bluetooth_supported() ? R_COUNT : R_BLUETOOTH)
#endif

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	i = s66_rows[i];
#endif
	(void)s;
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
		case R_DISPLAY:
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
			snprintf(b, n, "132 × 176");
			break;
#endif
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
		case R_KEYPAD:
			autolock_text(b, n, st_get(FW89_SYS_AUTOLOCK_S), "settings.auto_after");
			break;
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
		case R_BLUETOOTH: {
			struct fw89_bluetooth_status status;
			fw89_bluetooth_status(&status);
			snprintf(b, n, "%s", bt_state(status.state));
			break;
		}
		case R_RESET:
			snprintf(b, n, "%s", fw89_tr("settings.reset_sub"));
			break;
		default: {
			struct fw89_device dev;
			fw89_device_info(&dev);
			snprintf(b, n, "FW89 %s", dev.version);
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
	fw89_toast(fw89_tr(ret ? "settings.reset_failed" : "settings.reset_done"),
	        ret ? FW89_ICON_WARNING : FW89_ICON_CHECK_CIRCLE);
	fw89_screen_rebuild(s);
}

static void list_activate(fw89_screen *s, unsigned row) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	row = s66_rows[row];
#endif
	fw89_app *app = fw89_screen_app(s);
	if (rows[row].def) {
		fw89_screen_push(app, rows[row].def, NULL);
	} else if (row == R_DATETIME) {
		datetime_push(app);
	} else if (row == R_ABOUT) {
		fw89_app_start("about", NULL);
	} else if (row == R_BLUETOOTH) {
		struct bt_screen *bt = calloc(1, sizeof(*bt));
		if (!bt || !fw89_screen_push(app, &bt_def, bt)) {
			free(bt);
			fw89_toast(fw89_tr("settings.bt_failed"), FW89_ICON_WARNING);
		}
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
	(void)app;
	load_all();
}

static int settings_create(fw89_app *app) {
	load_all();
	fw89_subscribe(app, FW89_EV_MASK(FW89_EV_SETTING), on_event, NULL);
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_def fw89_app_settings = {
        .id = "settings",
        .name = "settings.name",
        .status = "settings.status",
        .icon = FW89_ICON_GEAR_SIX,
        .create = settings_create,
        .resume = settings_resume,
};
