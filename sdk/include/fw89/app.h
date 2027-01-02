/* SPDX-License-Identifier: MIT */
/*
 * Apps and their screens (doc/architecture.md section 6, "UI" and "SDK and app model"; D20;
 * sdk/README.md).
 *
 * An app is a static table entry (struct fw89_app_definition, listed at build time from apps/<name>/).
 * Several apps run at once: each running app has its own stack of screens, and leaving it (END,
 * the app switcher) pauses it without closing it. Backing out of its first screen closes it,
 * unless the app asked to keep running (fw89_app_set_keep_running).
 *
 * A screen is described by a struct fw89_screen_definition. Its build function creates the content with
 * the fw89/ui.h calls; the UI may call it again at any time (language or theme change), so it
 * builds from the app's state only. Everything runs on the UI thread, and every fw89_* function
 * is called on it (the timers and event callbacks of fw89/timer.h and fw89/bus.h run there too).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/icons.h>
#include <fw89/input.h>
#include <fw89/version.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fw89_app fw89_app;
typedef struct fw89_screen fw89_screen;

#define FW89_STRUCT_V_APP_DEFINITION 1
struct fw89_app_definition {
	const char *id;
	const char *name;        /* translation key or literal */
	const char *status_line; /* string key of the line under the name, or NULL */
	uint16_t icon;           /* enum fw89_icon */
	bool hidden_in_menu;
	int (*create)(fw89_app *app);
	void (*resume)(fw89_app *app);
	void (*pause)(fw89_app *app);
	void (*destroy)(fw89_app *app);
	bool (*key)(fw89_app *app, const struct fw89_key *key);
	void (*open)(fw89_app *app, const char *argument);
	int (*console_command)(fw89_app *app, int argc, char *argv[]);
};

void *fw89_app_data(fw89_app *app);
void fw89_app_set_data(fw89_app *app, void *data);
#define FW89_APP_SWITCHER_NAME_MAX 31 /* bytes of fw89_app_set_switcher_name's label (without NUL) */
/* The name the switcher shows for the running app instead of its own (Java: the MIDlet's),
   copied and cut at FW89_APP_SWITCHER_NAME_MAX bytes; NULL or "" goes back to the app's name. */
void fw89_app_set_switcher_name(fw89_app *app, const char *label);
/* Backing out of the first screen leaves the app running (Music while it plays). */
void fw89_app_set_keep_running(fw89_app *app, bool keep);
/* Keeps the backlight on and the keypad unlocked while on (a video playing): no timeouts until
   the app turns it off or closes. One app at a time: the last to turn it on holds it. */
void fw89_app_set_keep_screen_on(fw89_app *app, bool on);
/* Replace the motor pulse. Strength 0..100, duration 0..INT32_MAX ms. Zero in either
   cancels this app's pulse, as does closing the app. Returns the drive given to the motor, 0..84
   (0: too weak to turn it; before SDK 0.94 always 0), or a negative errno: -EBUSY while a call, a
   message or an alarm vibrates. A pulse longer than the phone's stock firmware gives is cut into
   shorter ones with pauses (SDK 0.97).
   Strength | FW89_VIBRATE_JAVA: as the stock firmware vibrates for a MIDlet, in short pulses, whole
   steps of 60 ms and never with a cable or a charger in (SDK 0.94). */
#define FW89_VIBRATE_JAVA 0x100
/* As the phone's stock firmware tests its motor, whatever the strength (SDK 0.97). */
#define FW89_VIBRATE_TEST 0x200
int fw89_app_vibrate(fw89_app *app, unsigned strength, uint32_t ms);
/* Closes the app: destroys its screens, then calls its destroy. An app from a file may call it from
   its own callback and start another app after it: its code and variables stay until the callback
   has returned. Started again before that, it finds its variables as it left them. */
void fw89_app_close(fw89_app *app);

/* Publish the current text of an FW89_WIDGET declared by this app. UI thread only.
 * Copies one UTF-8 line each (63 and 127 bytes, truncated at character boundaries).
 * Small widgets show the first line. Both lines are hidden on lock, cleared on close
 * or when first is NULL. Returns zero or a negative errno. */
int fw89_app_widget_set(fw89_app *app, const char *id, const char *first, const char *second);

/*
 * Brings app id to the front, starting it if it isn't running, then calls its open with arg
 * (if arg and open are not NULL). When an app calls it, the screens the started app pushes from
 * create or open go back to the calling app when they are backed out of (Files plays a song:
 * Now playing opens in Music, Back returns to Files). 0, -ENOENT for an unknown id, or the
 * error of create.
 */
int fw89_app_start(const char *id, const char *arg);
/*
 * Opens a file as Files does. A UI app declaring FW89_OPENS_FILES_WITH_EXTENSION receives the path first.
 * Otherwise a song plays in Music, documents and
 * archives, videos and pictures go to their viewers and anything else to the text and hex viewer.
 * Back from there returns to the calling app. Never runs or installs anything: -ENOTSUP for
 * FW89_FILE_PROGRAM (fw89/fs.h) and what is in /app/bin, which the user opens in Files.
 * Otherwise 0, or the error of the player or of fw89_app_start. (SDK 0.68)
 */
int fw89_file_open_in_app(const char *path);

/* True if app id is running (in front or in the background). */
bool fw89_app_is_running(const char *id);

/* The interface language: "en", "ru". */
const char *fw89_language_current_code(void);

/* Names in the order the library sorts them (lib/text): case and accents ignored, runs of digits
   by value ("Track 2" before "Track 10"); names equal that way are ordered by their bytes.
   Returns -1, 0 or 1. */
int fw89_name_compare(const char *a, const char *b);
/* True if a and b are the same name to the user: equal with case and accents ignored. */
bool fw89_name_equals(const char *a, const char *b);

void fw89_app_stop_vibrating(fw89_app *app);
int fw89_app_vibrate_like_midlet(fw89_app *app, uint32_t duration_ms);

#ifdef __cplusplus
}
#endif

#include <fw89/screen.h>
