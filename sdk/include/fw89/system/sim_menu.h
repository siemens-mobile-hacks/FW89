/* SPDX-License-Identifier: MIT */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif


/* One SIM Toolkit menu. Open returns the number of
 * items or a negative errno. Label 0 is the title, items start at 1.
 * Labels last until close. The display text lasts until done. Select, done
 * and close may run on a worker, one at a time. Only the immutable labels
 * may be read meanwhile. Select can return -ENODATA for success without text. */
struct fw89_sim_menu;
int fw89_sim_menu_open(struct fw89_sim_menu **out);
const char *fw89_sim_menu_label(struct fw89_sim_menu *menu, unsigned index);
int fw89_sim_menu_select_item(struct fw89_sim_menu *menu, unsigned index, const char **text);
void fw89_sim_menu_dismiss_text(struct fw89_sim_menu *menu);
void fw89_sim_menu_close(struct fw89_sim_menu *menu);

#ifdef __cplusplus
}
#endif
