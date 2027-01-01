/* SPDX-License-Identifier: MIT */
/* What the app switcher shows (switcher.c), for appmgr.c, which has the apps and the keys. */
#pragma once

#include "ui/core.h"

struct sw_view {
	struct fw89_app *const *run; /* most recently used first */
	unsigned n, focus;
	const struct fw89_app *idle; /* the idle screen's own among them */
	bool recording;              /* the screen */
};

/* The size of a card's picture. */
int32_t sw_thumb_w(void);
int32_t sw_thumb_h(void);

void sw_view_build(fw89_screen *s, lv_obj_t *body, const struct sw_view *v);

/* Whether # may close it. */
bool sw_closable(const struct sw_view *v, unsigned i);
/* Asks whether to close all but the one in focus; without another one nothing happens. */
void sw_ask_others(fw89_screen *s, const struct sw_view *v, void (*done)(fw89_screen *s, bool yes));
