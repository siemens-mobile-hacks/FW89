/* SPDX-License-Identifier: MIT */
#ifndef FW89_UI_MARQUEE_H
#define FW89_UI_MARQUEE_H

#include <stdbool.h>

#include "lvgl.h"

/* The label starts to scroll (LV_LABEL_LONG_MODE_SCROLL), or its text changes or stops: what was
 * drawn of the old text is dropped. */
void ui_marquee(lv_obj_t *label, bool on);

#endif
