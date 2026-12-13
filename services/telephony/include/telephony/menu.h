/* SPDX-License-Identifier: MIT */
#pragma once

struct telephony_menu;
int telephony_menu_open(struct telephony_menu **out);
const char *telephony_menu_label(struct telephony_menu *menu, unsigned index);
int telephony_menu_select(struct telephony_menu *menu, unsigned index, const char **text);
void telephony_menu_done(struct telephony_menu *menu);
void telephony_menu_close(struct telephony_menu *menu);
