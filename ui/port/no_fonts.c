/* SPDX-License-Identifier: MIT */
/* ui/theme/fonts.c for the SGOLD shell, which has no store for installed fonts: the built-in ones.
 */
#include "ui/core.h"

const lv_font_t *ui_font(enum ui_type t) {
	return ui_builtin_font(t);
}

void ui_fonts_start(void) {
}
