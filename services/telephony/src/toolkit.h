/* SPDX-License-Identifier: MIT */
/* SIM Toolkit's work with the card (toolkit.c). */
#pragma once

#include <siegsm/stk.h>

/* siegsm_config's callback. */
void telephony_toolkit_due(void *ctx);
/* The status thread: starts what is due. The milliseconds to the next poll, or -1. */
int telephony_toolkit_poll(void);

/* The card's menu, malloc'd, or NULL. */
struct siegsm_menu *telephony_toolkit_menu(void);
/* The card to oneself, for siegsm_menu_select() and siegsm_menu_done(). */
const struct siegsm_stk_app *telephony_toolkit_take(void);
void telephony_toolkit_give(void);
