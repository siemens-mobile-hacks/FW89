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

#ifdef __cplusplus
extern "C" {
#endif


typedef struct fw89_settings fw89_settings;

enum fw89_setting_type {
	FW89_SETTING_INT = 1,
	FW89_SETTING_BOOL,
	FW89_SETTING_STRING
};
#define FW89_STRUCT_V_SETTING 1
struct fw89_setting {
	uint16_t id;
	uint8_t type;               /* enum fw89_setting_type */
	const char *name;           /* for logs */
	int32_t min, max;           /* INT */
	int32_t default_value;      /* INT, BOOL */
	unsigned string_size;       /* STRING: bytes with the NUL, at most 256 */
	const char *default_string; /* STRING */
};
#define FW89_STRUCT_V_SETTINGS_DEFINITION 1
struct fw89_settings_definition {
	const char *name;
	uint16_t version;
	const struct fw89_setting *settings;
	unsigned count;
};

void fw89_settings_close(fw89_settings *settings);

/* Reads the stored value or its declared default. Unknown ID returns -ENOENT. Wrong key type
 * returns -EINVAL. */
int fw89_settings_get_bool(fw89_settings *settings, uint16_t id, bool *out);

/* Reads the stored value or its declared default. Unknown ID returns -ENOENT. Wrong key type
 * returns -EINVAL. */
int fw89_settings_get_int(fw89_settings *settings, uint16_t id, int32_t *out);

/* Reads the stored value or its declared default. Unknown ID returns -ENOENT. Wrong key type
 * returns -EINVAL. Short buffer returns -ENOSPC. */
int fw89_settings_get_string(fw89_settings *settings, uint16_t id, char *buffer, size_t size);

/* Validates unique nonzero key IDs, ranges, defaults and namespace. Borrows the static definition
 * until final close. Shared opens of a compatible schema see the same values. */
int fw89_settings_open(const struct fw89_settings_definition *definition, fw89_settings **out);

/* Atomically restores this namespace’s defaults. Other namespaces and phone settings are
 * unaffected. */
int fw89_settings_reset(fw89_settings *settings);

/* Validates the key and saves synchronously. A failed save keeps the previous value. */
int fw89_settings_set_bool(fw89_settings *settings, uint16_t id, bool value);

/* Validates the key and saves synchronously. A failed save keeps the previous value. */
int fw89_settings_set_int(fw89_settings *settings, uint16_t id, int32_t value);

/* Validates the key and saves synchronously. A failed save keeps the previous value. Reject invalid
 * UTF-8 and oversized values without truncation. */
int fw89_settings_set_string(fw89_settings *settings, uint16_t id, const char *value);

/* Reads a documented system preference as an integer. Rejects unassigned IDs, including 19. Missing
 * hardware can return -ENOSYS. */
/*
 * The phone's settings (Settings). Each is an int; a change applies at once and sends
 * FW89_EVENT_SYSTEM_SETTING. The owning service keeps each one; those whose service hasn't landed yet
 * return -ENOSYS (sdk/README.md lists which).
 */
enum fw89_system_setting {
	FW89_SYSTEM_SETTING_LANGUAGE = 1,    /* 0 English, 1 Russian */
	FW89_SYSTEM_SETTING_CLOCK_24H = 2,       /* 0 or 1 */
	FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES = 3,    /* UTC offset in minutes now, summer time included: -720 .. 840 */
	FW89_SYSTEM_SETTING_VOLUME = 4,          /* 0 .. FW89_VOLUME_MAX (fw89/audio.h) */
	FW89_SYSTEM_SETTING_KEY_TONE_VOLUME = 5,       /* 0 .. FW89_VOLUME_MAX: the level of fw89_audio_play_system_sound, 0 silent */
	FW89_SYSTEM_SETTING_EQUALIZER = 6,              /* enum fw89_equalizer; audiod */
	FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG = 7, /* 0 or 1; audiod */
	FW89_SYSTEM_SETTING_BRIGHTNESS = 8,      /* 1 .. 5; powerd */
	FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS = 9,     /* seconds; powerd */
	FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS = 10,      /* seconds, 0 never; powerd */
	FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING = 11,   /* tags without an encoding: 0 Latin-1, 1 Windows-1251; mediad */
	FW89_SYSTEM_SETTING_KEY_CLICKS = 12,      /* 0 or 1: a click on every key press, at the key tones' level */
	FW89_SYSTEM_SETTING_SLIDER_LOCK = 13,     /* enum fw89_slider_lock, on phones with a slider (fw89/device.h) */
	FW89_SYSTEM_SETTING_CPU_WIDGET = 14,      /* 0 or 1: the CPU's clock and load in the status bar (SDK 0.19) */
	FW89_SYSTEM_SETTING_CPU_MAX_MHZ = 15,     /* the CPU's top clock, 208 (default), 104 (SDK 0.19) or 52 MHz
	                             (SDK 0.21). S66 RAM: 104 (default), 52 or 26 MHz for this boot. */
	FW89_SYSTEM_SETTING_MEMORY_WIDGET = 16,      /* 0 or 1: free heap space in the status bar (SDK 0.38) */
	FW89_SYSTEM_SETTING_T9 = 17,       /* predictive prose input, default off */
	FW89_SYSTEM_SETTING_T9_LEARNING = 18, /* remember confirmed words and pairs */
	/* 19 was the next-word switch */
	FW89_SYSTEM_SETTING_LOGGING = 20, /* 0 or 1: the system and charging logs are kept; crash reports always
	                      are (SDK 0.65) */
	FW89_SYSTEM_SETTING_AUTOMATIC_TIME = 21, /* 0 or 1: the network sets the clock and the time zone (SDK 0.73) */
	FW89_SYSTEM_SETTING_SLIDER_SOUNDS = 22, /* 0 or 1: a tone when the slider opens or closes, at the key tones'
	                           level (SDK 0.78) */
	FW89_SYSTEM_SETTING_TIME_REGION = 23,   /* a region with its summer time (fw89_region_at), or 0: only the offset
	                           of FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES = 3, which setting that one leads back to. Reads
	                           0 too while the network tells another offset (SDK 0.82) */
	FW89_SYSTEM_SETTING_AUTO_ANSWER = 24,   /* 0 or 1: with a wired headset, a call is answered after 11 s (SDK 0.87) */
	FW89_SYSTEM_SETTING_MENU_THREE_ROWS = 25, /* 0 or 1: show three rows of the main menu, default on square screens (SDK 0.90) */
	FW89_SYSTEM_SETTING_BATTERY_PERCENT = 26, /* enum fw89_battery_percent_place (SDK 0.96) */
	FW89_SYSTEM_SETTING_SWITCHER_LIST = 27, /* 0 or 1: the switcher shows a list instead of cards, default on the
	                           screens smaller than 240 x 320 (SDK 0.99) */
	FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS = 28, /* 0 or 1: the letter keyboard has the Russian keycaps, whose
	                           letters lie elsewhere; on phones with a letter keyboard */
};

/* Where the status bar has the battery's percentage. */
enum fw89_battery_percent_place {
	FW89_BATTERY_PERCENT_HIDDEN,
	FW89_BATTERY_PERCENT_BESIDE_ICON, /* before the icon; in it where the bar is too full */
	FW89_BATTERY_PERCENT_INSIDE_ICON  /* in the icon: the default */
};

/* When closing the slider locks the keypad. Before SDK 0.96 only 0 and 1, for no and yes. */
enum fw89_slider_lock {
	FW89_SLIDER_LOCK_NEVER,
	FW89_SLIDER_LOCK_ON_IDLE_SCREEN, /* with nothing open over the idle screen: the default */
	FW89_SLIDER_LOCK_ALWAYS,
};

int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value);

#ifdef __cplusplus
}
#endif
