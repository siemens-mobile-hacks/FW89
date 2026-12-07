/* SPDX-License-Identifier: MIT */
/* The S75 panel strap's meaning (doc/hw/display.md, "S75 panel detection", fact 40). */
#include "panel.h"

enum panel_kind panel_from_strap(unsigned int bits) {
	bool both_low = (bits & 1u) != 0, cd_high = (bits & 2u) != 0, d0_high = (bits & 4u) != 0;

	if (!both_low && cd_high)
		return PANEL_KIND_LR38826A;
	if (!both_low && d0_high)
		return PANEL_KIND_PCF8882;
	if (both_low && cd_high && d0_high)
		return PANEL_KIND_SSD1286;
	return PANEL_KIND_UNKNOWN;
}

const char *panel_kind_name(enum panel_kind kind) {
	switch (kind) {
		case PANEL_KIND_SSD1286:
			return "ssd1286";
		case PANEL_KIND_LR38826A:
			return "lr38826a";
		case PANEL_KIND_PCF8882:
			return "pcf8882";
		default:
			return "unknown";
	}
}
