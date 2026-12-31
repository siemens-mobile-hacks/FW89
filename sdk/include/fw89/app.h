/* SPDX-License-Identifier: MIT */
/*
 * Apps and their screens (doc/architecture.md section 6, "UI" and "SDK and app model"; D20;
 * sdk/README.md).
 *
 * An app is a static table entry (struct fw89_app_def, listed at build time from apps/<name>/).
 * Several apps run at once: each running app has its own stack of screens, and leaving it (END,
 * the app switcher) pauses it without closing it. Backing out of its first screen closes it,
 * unless the app asked to keep running (fw89_app_keep_running).
 *
 * A screen is described by a struct fw89_screen_def. Its build function creates the content with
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

typedef struct fw89_app fw89_app;
typedef struct fw89_screen fw89_screen;

#define FW89_STRUCT_V_APP_DEF 1
struct fw89_app_def {
	const char *id;     /* short, unique: "notes" */
	const char *name;   /* string key (fw89_tr) of the name shown in the menu and the switcher */
	const char *status; /* string key of the line under the name in the main menu, or NULL */
	uint16_t icon;      /* enum fw89_icon (fill weight in the menu tile and the switcher) */
	/* Pushes the first screen. Returns 0, or a negative errno to fail the start. */
	int (*create)(fw89_app *app);
	void (*resume)(fw89_app *app); /* back in front (not after create) */
	void (*pause)(fw89_app *app);  /* left running in the background */
	/* The app closes; its screens and timers are gone already. Called after a create that failed
	   too: what that had not set up yet is still unset (fw89_app_data() is NULL). */
	void (*destroy)(fw89_app *app);
	/* Keys no screen used; true if handled. May be NULL. */
	bool (*key)(fw89_app *app, const struct fw89_key *k);
	/* Started by fw89_app_start() with an argument ("now-playing", a path), after create or
	   resume. May be NULL. */
	void (*open)(fw89_app *app, const char *arg);
	/* Not listed in the main menu; another app starts it with fw89_app_start() (About, from
	   Settings). The switcher shows it while it runs. */
	bool menu_hidden;
	/* A console command of the app's own for debug builds, "fw89 <id> ARGS...": called on the
	   UI thread with the running app (started first if need be) and ARGS (argv[0] is the
	   first word after the id). It prints "<id>: ..." lines; returns 0 or -1. May be NULL. */
	int (*command)(fw89_app *app, int argc, char *argv[]);
};

#define FW89_STRUCT_V_SCREEN_DEF 1
struct fw89_screen_def {
	const char *id; /* for tests and the switcher: "folder", "settings" */
	void (*build)(fw89_screen *s);
	/* Called first for every key while the screen is in front; true if handled. May be NULL. */
	bool (*key)(fw89_screen *s, const struct fw89_key *k);
	/* A list row was chosen (centre, or its digit). May be NULL. */
	void (*activate)(fw89_screen *s, unsigned row);
	/* The screen is going away (popped, or its app closed). May be NULL. */
	void (*destroy)(fw89_screen *s);
	/* The line under the app's name in the switcher ("Now playing · title", a folder name);
	   NULL for the screen's title. */
	const char *(*where)(fw89_screen *s);
};

void *fw89_app_data(fw89_app *app);
void fw89_app_set_data(fw89_app *app, void *data);
#define FW89_APP_LABEL_MAX 31 /* bytes of fw89_app_set_label's label (without NUL) */
/* The name the switcher shows for the running app instead of its own (Java: the MIDlet's),
   copied and cut at FW89_APP_LABEL_MAX bytes; NULL or "" goes back to the app's name. */
void fw89_app_set_label(fw89_app *app, const char *label);
const struct fw89_app_def *fw89_app_def(fw89_app *app);
/* Backing out of the first screen leaves the app running (Music while it plays). */
void fw89_app_keep_running(fw89_app *app, bool keep);
/* Keeps the backlight on and the keypad unlocked while on (a video playing): no timeouts until
   the app turns it off or closes. One app at a time: the last to turn it on holds it. */
void fw89_app_keep_screen_on(fw89_app *app, bool on);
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
/* Restarts the phone as the Phone menu's Restart does: the shutdown screen, audio stopped, files
   synced, then powerd's reset. Returns at once; the phone goes on until then. (SDK 0.48) */
void fw89_restart(void);
/* Closes the app: destroys its screens, then calls its destroy. An app from a file may call it from
   its own callback and start another app after it: its code and variables stay until the callback
   has returned. Started again before that, it finds its variables as it left them. */
void fw89_app_close(fw89_app *app);

/*
 * Brings app id to the front, starting it if it isn't running, then calls its open with arg
 * (if arg and open are not NULL). When an app calls it, the screens the started app pushes from
 * create or open go back to the calling app when they are backed out of (Files plays a song:
 * Now playing opens in Music, Back returns to Files). 0, -ENOENT for an unknown id, or the
 * error of create.
 */
int fw89_app_start(const char *id, const char *arg);
/*
 * Opens a file as Files does. A UI app declaring FW89_FILE_EXTENSION receives the path first.
 * Otherwise a song plays in Music, documents and
 * archives, videos and pictures go to their viewers and anything else to the text and hex viewer.
 * Back from there returns to the calling app. Never runs or installs anything: -ENOTSUP for
 * FW89_FILE_PROGRAM (fw89/fs.h) and what is in /app/bin, which the user opens in Files.
 * Otherwise 0, or the error of the player or of fw89_app_start. (SDK 0.68)
 */
int fw89_open_file(const char *path);
/* The apps of this build, in menu order: count, then each def (NULL past the end). */
unsigned fw89_app_count(void);
const struct fw89_app_def *fw89_app_at(unsigned index);
/* True if app id is running (in front or in the background). */
bool fw89_app_running(const char *id);

/* Pushes a screen on the app's stack and shows it if the app is in front. */
fw89_screen *fw89_screen_push(fw89_app *app, const struct fw89_screen_def *def, void *ctx);
/* Back one screen: pops s (which must be the app's top screen). */
void fw89_screen_pop(fw89_screen *s);
/* A screen in place of all of the app's, as its first one (SDK 0.102). Not from a callback of one
   of them. */
fw89_screen *fw89_screen_first(fw89_app *app, const struct fw89_screen_def *def, void *ctx);
/* A screen on top of BELOW, one of its app's, in place of all above that one, which may be the
   caller's (SDK 0.105). DEF NULL: BELOW itself is on top again; returns it. */
fw89_screen *fw89_screen_above(fw89_screen *below, const struct fw89_screen_def *def, void *ctx);
/* Builds the screen again from its def (after the app's state changed). */
void fw89_screen_rebuild(fw89_screen *s);
void *fw89_screen_ctx(fw89_screen *s);
fw89_app *fw89_screen_app(fw89_screen *s);

/* The translated string of a key in assets/strings/<lang>.toml; the key itself if missing. */
const char *fw89_tr(const char *key);
/* The plural form for n, with "{n}" replaced by n, into buf. Returns buf. */
const char *fw89_trn(const char *key, long n, char *buf, size_t len);
/* The interface language: "en", "ru". */
const char *fw89_lang(void);
/* A size as the UI shows it, in the interface language: "612 B", "88 KB", "7.3 MB", "3.8 GB". */
void fw89_format_size(char *buf, size_t len, uint64_t bytes);

/* Names in the order the library sorts them (lib/text): case and accents ignored, runs of digits
   by value ("Track 2" before "Track 10"); names equal that way are ordered by their bytes.
   Returns -1, 0 or 1. */
int fw89_collate(const char *a, const char *b);
/* True if a and b are the same name to the user: equal with case and accents ignored. */
bool fw89_same_name(const char *a, const char *b);

/* Unpacks raw deflate data (RFC 1951, as zlib's wbits -15 writes it) into out. Returns the bytes
   unpacked; -EINVAL if the data isn't deflate or unpacks to more than out_len bytes, -ENOMEM. */
long fw89_inflate(void *out, size_t out_len, const void *in, size_t in_len);
