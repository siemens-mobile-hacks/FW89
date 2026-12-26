/* SPDX-License-Identifier: MIT */
/* Choosing what a place of the main menu or a speed dial key opens (fw89/system/target.h), for
   FW89's own apps: apps/mainmenu/pick.c is built into Main menu and Speed dial. */
#pragma once

#include <fw89/fw89.h>
#include <fw89/system/target.h>

struct target_pick {
	const char *title;
	bool numbers;       /* phone numbers too */
	const char *number; /* the one to edit, or NULL */
	/* Saves t. An error text keeps the picker open; NULL closes it. */
	const char *(*done)(const struct fw89_target *t, void *ctx);
	void *ctx;
};

/* The title and the number are copied. NULL when there is no memory. */
fw89_screen *target_pick(fw89_app *app, const struct target_pick *def);
