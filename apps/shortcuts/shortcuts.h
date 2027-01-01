/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/fw89.h>

void target_search(fw89_app *app);

/* The speed dial keys (speed.c), as the only screen. */
void speed_open(fw89_app *app);
/* The picker for the key '1' to '9', which was held on the idle screen. */
void speed_pick(fw89_app *app, char digit);
void speed_free(void);
