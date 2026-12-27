/* SPDX-License-Identifier: MIT */
/*
 * Settings (doc/architecture.md section 6, "Time and settings"): an app's own settings, and the
 * phone's settings by number. A thin layer over lib/settings: every namespace is one small file
 * under /data/fw89var/settings, replaced safely on every change (D28), so a power cut keeps the
 * old value or the new one. Keys missing from the file have their defaults.
 *
 * An app's namespace is a table of keys, like lib/settings' own; its file is
 * /data/fw89var/settings/app-<name>. Ids are stored in the file: never give an id another
 * meaning. A file with an older version keeps the values of the keys whose id and type still
 * match.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum fw89_setting_type {
	FW89_SETTING_INT = 1,
	FW89_SETTING_BOOL,
	FW89_SETTING_STR
};

#define FW89_STRUCT_V_SETTING 1
struct fw89_setting {
	uint16_t id;
	uint8_t type;     /* enum fw89_setting_type */
	const char *name; /* for logs */
	int32_t min, max; /* INT: the range; STR: the capacity with the NUL (at most 256) */
	int32_t def;      /* INT, BOOL */
	const char *def_str;
};

#define FW89_STRUCT_V_SETTINGS_DEF 1
struct fw89_settings_def {
	const char *name; /* letters, digits, '_' and '-'; at most 20 characters */
	uint16_t version;
	const struct fw89_setting *keys;
	unsigned count;
};

typedef struct fw89_settings fw89_settings;

/* Opens the namespace; NULL with errno set (EINVAL for a bad table). Opening one that is open
   already shares its values. */
fw89_settings *fw89_settings_open(const struct fw89_settings_def *def);
void fw89_settings_close(fw89_settings *st);

int32_t fw89_settings_get_int(fw89_settings *st, uint16_t id);
bool fw89_settings_get_bool(fw89_settings *st, uint16_t id);
/* Copies the string into buf; returns its length. */
size_t fw89_settings_get_str(fw89_settings *st, uint16_t id, char *buf, size_t len);
/* Save at once. 0, or -ENOENT (no such key), -EINVAL (wrong type), -ERANGE, -E2BIG, -EILSEQ
   (not UTF-8), or the error of the save. */
int fw89_settings_set_int(fw89_settings *st, uint16_t id, int32_t value);
int fw89_settings_set_bool(fw89_settings *st, uint16_t id, bool value);
int fw89_settings_set_str(fw89_settings *st, uint16_t id, const char *value);
/* Back to the defaults. */
int fw89_settings_reset(fw89_settings *st);

/*
 * The phone's settings (Settings). Each is an int; a change applies at once and sends
 * FW89_EV_SETTING. The owning service keeps each one; those whose service hasn't landed yet
 * return -ENOSYS (sdk/README.md lists which).
 */
enum fw89_sys_setting {
	FW89_SYS_LANGUAGE = 1,    /* 0 English, 1 Russian */
	FW89_SYS_CLOCK_24H,       /* 0 or 1 */
	FW89_SYS_TIMEZONE_MIN,    /* UTC offset in minutes now, summer time included: -720 .. 840 */
	FW89_SYS_VOLUME,          /* 0 .. FW89_VOLUME_MAX (fw89/audio.h) */
	FW89_SYS_KEY_TONES,       /* 0 .. FW89_VOLUME_MAX: the level of fw89_audio_beep, 0 silent */
	FW89_SYS_EQ,              /* enum fw89_eq; audiod */
	FW89_SYS_PAUSE_ON_UNPLUG, /* 0 or 1; audiod */
	FW89_SYS_BRIGHTNESS,      /* 1 .. 5; powerd */
	FW89_SYS_BACKLIGHT_S,     /* seconds; powerd */
	FW89_SYS_AUTOLOCK_S,      /* seconds, 0 never; powerd */
	FW89_SYS_LEGACY_CP1251,   /* tags without an encoding: 0 Latin-1, 1 Windows-1251; mediad */
	FW89_SYS_KEY_CLICKS,      /* 0 or 1: a click on every key press, at the key tones' level */
	FW89_SYS_SLIDER_LOCK,     /* enum fw89_slider_lock, on phones with a slider (fw89/device.h) */
	FW89_SYS_CPU_WIDGET,      /* 0 or 1: the CPU's clock and load in the status bar (SDK 0.19) */
	FW89_SYS_CPU_MAX_MHZ,     /* the CPU's top clock, 208 (default), 104 (SDK 0.19) or 52 MHz
	                             (SDK 0.21). S66 RAM: 104 (default), 52 or 26 MHz for this boot. */
	FW89_SYS_RAM_WIDGET,      /* 0 or 1: free heap space in the status bar (SDK 0.38) */
	FW89_SYS_T9,       /* predictive prose input, default off */
	FW89_SYS_T9_LEARN, /* remember confirmed words and pairs */
	/* 19 was the next-word switch */
	FW89_SYS_LOGGING = 20, /* 0 or 1: the system and charging logs are kept; crash reports always
	                      are (SDK 0.65) */
	FW89_SYS_TIME_AUTO, /* 0 or 1: the network sets the clock and the time zone (SDK 0.73) */
	FW89_SYS_SLIDER_SOUNDS, /* 0 or 1: a tone when the slider opens or closes, at the key tones'
	                           level (SDK 0.78) */
	FW89_SYS_TIME_REGION,   /* a region with its summer time (fw89_region_at), or 0: only the offset
	                           of FW89_SYS_TIMEZONE_MIN, which setting that one leads back to. Reads
	                           0 too while the network tells another offset (SDK 0.82) */
	FW89_SYS_AUTO_ANSWER,   /* 0 or 1: with a wired headset, a call is answered after 11 s (SDK 0.87) */
	FW89_SYS_MENU_3X3, /* 0 or 1: show three rows of the main menu, default on square screens (SDK 0.90) */
	FW89_SYS_BATTERY_PERCENT, /* enum fw89_battery_percent (SDK 0.96) */
	FW89_SYS_SWITCHER_LIST, /* 0 or 1: the switcher shows a list instead of cards, default on the
	                           screens smaller than 240 x 320 (SDK 0.98) */
};

/* Where the status bar has the battery's percentage. */
enum fw89_battery_percent {
	FW89_PERCENT_OFF,
	FW89_PERCENT_BESIDE, /* before the icon; in it where the bar is too full */
	FW89_PERCENT_INSIDE  /* in the icon: the default */
};

/* When closing the slider locks the keypad. Before SDK 0.96 only 0 and 1, for no and yes. */
enum fw89_slider_lock {
	FW89_SLIDER_LOCK_NEVER,
	FW89_SLIDER_LOCK_IDLE, /* with nothing open over the idle screen: the default */
	FW89_SLIDER_LOCK_ALWAYS,
};

int fw89_sys_get(int id, int32_t *value);
int fw89_sys_set(int id, int32_t value);
/* Every phone setting above back to its default ("Reset settings"). Files, the library, app
   settings, the time and the time zone stay. 0, or the first error (the other settings are still
   reset). */
int fw89_sys_reset(void);
