/* SPDX-License-Identifier: MIT */
/* Developer → SIM card (doc/ui/README.md). */
#pragma once

#include <fw89/fw89.h>

extern const struct fw89_screen_definition sim_screen;
/* fw89 developer sim: the screen's text without the card's and the subscriber's numbers. */
void sim_print(void);
