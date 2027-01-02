/* SPDX-License-Identifier: MIT */
/* What the phone's keys do (fw89/system/keys.h; doc/ui/README.md, "Keys"), for the app manager,
 * which does it. */
#pragma once

#include <stdbool.h>

#include <fw89/system/keys.h>

enum ui_act {
	UI_ACT_SWITCHER,
	UI_ACT_IDLE_MENU, /* the idle screen; on it, the Phone menu */
	UI_ACT_IDLE,
	UI_ACT_BACK,
	UI_ACT_STOP,
	UI_ACT_SCREEN_OFF,
	UI_ACT_BACK_OFF, /* back; on the idle screen, the screen off */
	UI_ACT_LOCK,
	UI_ACT_NOW_PLAYING,
	UI_ACT_PLAY_PAUSE,
	UI_ACT_NEXT,
	UI_ACT_PREV,
	UI_ACT_VOLUME_UP,
	UI_ACT_VOLUME_DOWN,
	UI_ACT_CAMERA,
	UI_ACT_APP,
	UI_ACT_PAGE,
	UI_ACT_CALL,
	UI_ACT_NOTHING,
	UI_ACT_COUNT,
};

/* Whether ROLE is a key of this phone that Settings, Keys lists. */
bool ui_keys_has(int role);
/* What the key does. t, unless NULL: the target of APP, PAGE and CALL. */
enum ui_act ui_keys_act(int role, bool hold, struct fw89_target *t);

static inline bool ui_act_volume(enum ui_act a) {
	return a == UI_ACT_VOLUME_UP || a == UI_ACT_VOLUME_DOWN;
}

/* Those that change nothing on the screen but a toast: they work on a dark one too. */
static inline bool ui_act_media(enum ui_act a) {
	return a >= UI_ACT_PLAY_PAUSE && a <= UI_ACT_VOLUME_DOWN;
}

/* The action of a target's id; UI_ACT_COUNT for one that isn't a key's. */
enum ui_act ui_keys_act_of(const char *id);

/* Tests: the choices are read from the files again. */
void ui_keys_forget(void);
