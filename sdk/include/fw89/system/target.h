/* SPDX-License-Identifier: MIT */
/*
 * What a speed dial key, a place of the main menu or a key of the idle screen opens
 * (doc/ui/README.md, "Targets"), for FW89's own apps. Call from the UI thread.
 *
 * A target is a name that stays the same over a restart and an update, never a position:
 *   tel:NUMBER   a phone number (speed dial only)
 *   app:ID       an app of the image or an installed package
 *   java:PATH    a Java program, by its jar
 *   set:PAGE     a page of Settings (fw89_settings_page_at)
 *   act:NAME     something a key does (fw89/system/keys.h, fw89_idle_action_at)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/app.h>
#include <fw89/input.h>
#include <fw89/bus.h>
#include <fw89/system/java.h>

#define FW89_TARGET_ID_MAX   (FW89_JAVA_PATH_MAX + 6)
#define FW89_TARGET_NAME_MAX 97

#define FW89_TARGET_NUMBER "tel:"
#define FW89_TARGET_APP    "app:"
#define FW89_TARGET_JAVA   "java:"
#define FW89_TARGET_PAGE   "set:"
#define FW89_TARGET_ACTION "act:"
#define FW89_TARGET_MENU   FW89_TARGET_ACTION "main-menu"
#define FW89_TARGET_DIAL   FW89_TARGET_ACTION "dial:" /* the dialler with the sign that follows */

struct fw89_target {
	char id[FW89_TARGET_ID_MAX]; /* "" for nothing */
	/* Its name when it was chosen, for the time when it can't be looked up: its package is gone,
	   the card is out. */
	char name[FW89_TARGET_NAME_MAX];
};

/* What follows prefix in id, or NULL when id is of another kind. */
const char *fw89_target_is(const char *id, const char *prefix);

struct fw89_target_look {
	char name[FW89_TARGET_NAME_MAX]; /* in the interface's language */
	uint16_t icon;
	/* For fw89_row.app, or NULL: the app, or a Java program's whole id, which stands for its own icon.
	   Points into the target. */
	const char *app;
	bool data;       /* the name is data, not the interface's text */
	bool missing;    /* opening it would only say why it can't */
};

void fw89_target_look(const struct fw89_target *t, struct fw89_target_look *out);
/* Opens it as the user would from the menu; Back returns to where it was opened. Shows why it
   can't. 0 or a negative errno. */
int fw89_target_open(const struct fw89_target *t);
/* The name of an app in the menu, Other and the lists of targets. */
const char *fw89_app_menu_name(const struct fw89_app_definition *def);
/* The apps a target can be, unsorted: the image's that the user can open by themselves, then the
   installed ones that the image doesn't have. False past the end. */
bool fw89_target_app_at(unsigned index, struct fw89_target *out);

/* The pages of Settings, in its menus' order, each after the one it is on: "sound/equalizer" is on
   "sound". Never give an id another meaning: they are in the users' files. */
struct fw89_settings_page {
	const char *id;
	const char *name; /* string key */
	uint16_t icon;
	const char *app, *arg; /* what opens it; app NULL for Settings with "page:ID" */
};
/* NULL past the end. Only those this phone has. */
const struct fw89_settings_page *fw89_settings_page_at(unsigned index);
/* "Sound · Equalizer" for the page "sound/equalizer/x"; "Settings" for one on Settings' list. */
void fw89_settings_page_where(const char *id, char *buf, size_t len);

/*
 * The main menu's places: 0 to 8 are keys 1 to 9, FW89_MENU_OTHER is *, then 0 and #. A place has
 * the default until it is given another target or emptied. The idle screen's keys are the places
 * after them, its digits in the menu's order. Places are in the users' files: never renumber them.
 */
#define FW89_MENU_PLACES      12
#define FW89_MENU_OTHER       9
#define FW89_PLACE_SOFT_LEFT  12
#define FW89_PLACE_SOFT_RIGHT 13
#define FW89_PLACE_CENTER     14
#define FW89_PLACE_UP         15
#define FW89_PLACE_DOWN       16
#define FW89_PLACE_LEFT       17
#define FW89_PLACE_RIGHT      18
#define FW89_PLACE_SEND       19
#define FW89_PLACE_DIGITS     20 /* 1 to 9, *, 0, # */
#define FW89_PLACES           (FW89_PLACE_DIGITS + FW89_MENU_PLACES)

/* The grid and its folders use keypad order, including the bottom row. */
static inline int fw89_menu_key_index(const struct fw89_key *k) {
	int d = fw89_key_digit(k);
	if (d >= 0)
		return d ? d - 1 : 10;
	return k->code == FW89_KEY_CODE_STAR ? 9 : k->code == FW89_KEY_CODE_HASH ? 11 : -1;
}

/* False for an empty place, also when the default isn't in this phone's image. */
bool fw89_menu_get(unsigned place, struct fw89_target *out);
/* t NULL: empty. 0 or a negative errno: nothing changed then. */
int fw89_menu_set(unsigned place, const struct fw89_target *t);
int fw89_menu_swap(unsigned a, unsigned b);
/* Asks before the folder at PLACE goes, with its shortcuts. False, and nothing is asked, when there is
   none. */
bool fw89_menu_folder_ask(fw89_screen *s, unsigned place, bool replace,
        void (*answered)(fw89_screen *s, bool yes));
/* WAS left the menu: says so if it is in Other now. */
void fw89_menu_left(const struct fw89_target *was);
/* Back to the defaults: the menu's places, the idle screen's keys, all of them. */
int fw89_menu_reset(void);
int fw89_idle_keys_reset(void);
int fw89_places_reset(void);
/* The actions a key of the idle screen can have; false past the end. */
bool fw89_idle_action_at(unsigned place, unsigned index, struct fw89_target *out);
/* What the idle screen writes above a softkey: its target's name, short for an app of the image
   ("Music", not "Mediaplayer"); "" for an empty place. */
void fw89_place_label(unsigned place, char *buf, size_t len);
/* Whether a query typed on the keypad finds name, as in Contacts: the start of any word, a digit
   standing for its key's Latin and Russian letters. */
bool fw89_name_matches(const char *name, const char *query);
