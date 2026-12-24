/* SPDX-License-Identifier: MIT */
/* For the updater (os/updater) only: display.c built with FW89_UPDATER. */
#pragma once

/* Goes on with the panel as FW89 left it, lit and awake: no reset, nothing cleared. PANEL_STRAP is
 * display_get_info()'s. 0 or a negative errno. */
int display_adopt(int panel_strap);
