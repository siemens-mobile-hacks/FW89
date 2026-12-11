/* SPDX-License-Identifier: MIT */
#pragma once

/* S75 only: the W2182 and its flash LED gate before the display (w2182.c). */
int hal_dif_w2182_start(void);

/*
 * S75 with the W2182 in the pin bypass: the strap bits (as hal_dif_panel_strap()) of the panel the
 * chip-side strap found (doc/hw/w2182.md fact 38); -ENODEV otherwise.
 */
int hal_dif_w2182_panel_strap(void);
