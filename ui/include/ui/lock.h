/* SPDX-License-Identifier: MIT */
/*
 * The keypad lock's rules (doc/ui/README.md, "Keypad lock"): what a key does while the keypad is
 * locked, and whether closing the slider locks it. The app manager says how things are and acts.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/input.h>

/* Where the slider is. A phone without one is always open. */
enum ui_slider {
	UI_SLIDER_OPEN,
	UI_SLIDER_BETWEEN, /* between its ends: the lock stays as it was */
	UI_SLIDER_CLOSED,  /* over the number keys: # can't be reached */
};

struct ui_lock_at {
	bool closed;
	bool asking;      /* "Press OK to unlock" is shown */
	bool alarm;       /* an alarm rings, or asks whether to switch on */
	bool call_screen; /* the call screen takes the keys */
	bool call;        /* a call rings or goes on */
};

enum ui_lock_act {
	UI_LOCK_PASS, /* not the lock's: the key does what it does unlocked */
	UI_LOCK_DROP,
	UI_LOCK_HINT, /* how to unlock */
	UI_LOCK_HOLD, /* the same, with # going down */
	UI_LOCK_ASK,  /* END on the closed phone: "Press OK to unlock" */
	UI_LOCK_STAY, /* the question closes, the lock stays */
	UI_LOCK_OPEN, /* unlock */
};

/* A key that reaches the UI while the keypad is locked. */
enum ui_lock_act ui_lock_key(const struct ui_lock_at *at, const struct fw89_key *k);

/* Closing the slider with FW89_SYSTEM_SETTING_SLIDER_LOCK at SETTING. idle: nothing is open over the idle
   screen. */
bool ui_lock_on_close(int32_t setting, bool idle);
