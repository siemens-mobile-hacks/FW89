/* SPDX-License-Identifier: MIT */
/*
 * Apps and their screens (doc/architecture.md section 6, "UI" and "SDK and app model"; D20).
 * Provisional: T4.2 defines what its app manager and demo app need; T4.4 completes the SDK and
 * may change it until FW89_API_VERSION 1.
 *
 * An app is a static table entry (struct fw89_app_def, listed at build time from apps/<name>/).
 * Several apps run at once: each running app has its own stack of screens, and leaving it (END
 * held, the app switcher) pauses it without closing it. Backing out of its first screen closes it,
 * unless the app asked to keep running (fw89_app_keep_running).
 *
 * A screen is described by a struct fw89_screen_def. Its build function creates the content with
 * the fw89/ui.h calls; the UI may call it again at any time (language or theme change), so it
 * builds from the app's state only. Everything runs on the UI thread.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/icons.h>
#include <fw89/input.h>

#define FW89_API_VERSION 0

typedef struct fw89_app fw89_app;
typedef struct fw89_screen fw89_screen;

struct fw89_app_def {
	const char *id;   /* short, unique: "uidemo" */
	const char *name; /* string key (fw89_tr) of the name shown in the menu and the switcher */
	const char *status; /* string key of the line under the name in the main menu, or NULL */
	uint16_t icon;    /* enum fw89_icon (fill weight in the menu tile and the switcher) */
	/* Pushes the first screen. Returns 0, or a negative errno to fail the start. */
	int (*create)(fw89_app *app);
	void (*resume)(fw89_app *app); /* back in front (not after create) */
	void (*pause)(fw89_app *app);  /* left running in the background */
	void (*destroy)(fw89_app *app);
	/* Keys no screen used; true if handled. May be NULL. */
	bool (*key)(fw89_app *app, const struct fw89_key *k);
};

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
const struct fw89_app_def *fw89_app_def(fw89_app *app);
/* Backing out of the first screen leaves the app running (Music while it plays). */
void fw89_app_keep_running(fw89_app *app, bool keep);
/* Closes the app: destroys its screens, then calls its destroy. */
void fw89_app_close(fw89_app *app);

/* Pushes a screen on the app's stack and shows it if the app is in front. */
fw89_screen *fw89_screen_push(fw89_app *app, const struct fw89_screen_def *def, void *ctx);
/* Back one screen: pops s (which must be the app's top screen). */
void fw89_screen_pop(fw89_screen *s);
/* Builds the screen again from its def (after the app's state changed). */
void fw89_screen_rebuild(fw89_screen *s);
void *fw89_screen_ctx(fw89_screen *s);
fw89_app *fw89_screen_app(fw89_screen *s);

/* The translated string of a key in assets/strings/<lang>.toml; the key itself if missing. */
const char *fw89_tr(const char *key);
/* The plural form for n, with "{n}" replaced by n, into buf. Returns buf. */
const char *fw89_trn(const char *key, long n, char *buf, size_t len);
