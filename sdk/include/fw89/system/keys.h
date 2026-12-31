/* SPDX-License-Identifier: MIT */
/*
 * What the phone's keys do on every screen (doc/ui/README.md, "Keys"), for FW89's own apps: the keys
 * of Settings, Keys and what a press and a hold of each does. A key is known by its role (enum
 * fw89_key_role). Call from the UI thread.
 *
 * A choice is a target (fw89/system/target.h): an action's, "act:NAME", or the app, the page of
 * Settings or the number that the key opens.
 */
#pragma once

#include <stdbool.h>

#include <fw89/system/target.h>

#define FW89_TARGET_ACTION "act:"

/* The phone's keys in the page's order, the softkeys last; FW89_KEY_ROLE_NONE past the end. */
int fw89_keys_at(unsigned index);
/* "END", "Voice memo": as the phone's own keypad has it. */
const char *fw89_keys_name(int role);
/* A softkey's press always does what the screen shows: it has a hold only. */
bool fw89_keys_has_press(int role);

/* The actions this phone has, in the page's order; NULL past the end. */
struct fw89_key_action {
	/* "act:NAME", or for one that asks what to open only the kind: FW89_TARGET_APP,
	   FW89_TARGET_PAGE, FW89_TARGET_NUMBER. */
	const char *id;
	const char *name; /* in the interface's language, short on a small screen */
};
const struct fw89_key_action *fw89_keys_action_at(unsigned index);
/* The index of what the key does. */
unsigned fw89_keys_action(int role, bool hold);
/* The action's name, or that of what it opens. True for one that does something, and still can. */
bool fw89_keys_text(int role, bool hold, char *buf, size_t len);

/* t is copied; its name may be empty. 0 or a negative errno: nothing changed then. */
int fw89_keys_set(int role, bool hold, const struct fw89_target *t);
/* Every key back to its default. */
int fw89_keys_reset(void);
