/* SPDX-License-Identifier: MIT */
/* The main menu's places and the idle screen's softkeys: the defaults, and what the user changed of
   them. */
#pragma once

#include <fw89/system/target.h>

/* The target of a place: its id ("" for an empty one) and the name saved with it. *own: the user
   chose it. The strings hold until the layout changes. */
void menu_store_get(unsigned place, const char **id, const char **name, bool *own);
/* Gives n places their targets in one save; an id "" empties a place. */
struct menu_change {
	unsigned place;
	const char *id, *name;
};
int menu_store_set(const struct menu_change *c, unsigned n);
/* n places from first on back to their defaults. */
int menu_store_reset(unsigned first, unsigned n);
/* Forgets what was read, for tests: the next call reads the file. */
void menu_store_forget(void);
