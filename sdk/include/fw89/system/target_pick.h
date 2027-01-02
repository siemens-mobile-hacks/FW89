/* SPDX-License-Identifier: MIT */
/* Choosing what a speed dial key, a key of the idle screen or a place of the main menu opens
   (fw89/system/target.h): ui/sdk/target_pick.c. */
#pragma once

#include <fw89/fw89.h>
#include <fw89/system/target.h>

/* What to choose from; for one kind the picker opens on it, under its own title. */
enum target_pick_kind { TARGET_PICK_ANY, TARGET_PICK_APP, TARGET_PICK_PAGE, TARGET_PICK_NUMBER };

void target_search(fw89_app *app);

struct target_pick {
	uint32_t kinds;
	bool (*chosen)(fw89_screen *, const struct fw89_launchable *, void *);
	const char *title;
	uint8_t only;       /* enum target_pick_kind */
	bool numbers;       /* phone numbers too, unless only one kind */
	const char *number; /* the one to edit, or NULL */
	uint8_t idle_place; /* the key of the idle screen it is for, which can have actions too; or 0 */
	/* Saves t. An error text keeps the picker open; NULL closes it. */
	const char *(*done)(const struct fw89_target *t, void *ctx);
	void *ctx;
};

/* The title and the number are copied. NULL when there is no memory. */
fw89_screen *target_pick(fw89_app *app, const struct target_pick *def);
