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

/* CS1 follows a driven pin: low with it low, high with it high. */
static bool follows(unsigned int bits, unsigned int pair) {
	return (bits >> (2u * pair) & 3u) == 2u;
}

struct el71_panel el71_panel_from_strap(unsigned int bits, bool hwid_28) {
	bool cd = follows(bits, 0), d0 = follows(bits, 1), d1 = follows(bits, 2);

	if (cd)
		return (struct el71_panel){
		        .type = hwid_28 ? EL71_PANEL_L5F30007T : EL71_PANEL_PD161971A,
		        .sub = (d0 ? 0u : 2u) + (d1 ? 0u : 1u),
		};
	if (d0 && d1)
		return (struct el71_panel){.type = EL71_PANEL_PD161971A, .sub = 3};
	return (struct el71_panel){.type = EL71_PANEL_JBT6K71, .sub = d0 ? 2u : d1 ? 0u : 1u};
}

const char *el71_panel_name(enum el71_panel_type type) {
	static const char *const names[] = {
	        [EL71_PANEL_L2F50333T] = "l2f50333t",
	        [EL71_PANEL_L5F30007T] = "l5f30007t",
	        [EL71_PANEL_JBT6K71] = "jbt6k71",
	        [EL71_PANEL_PD161971A] = "pd161971a",
	};

	return (unsigned int)type < sizeof(names) / sizeof(names[0]) ? names[type] : "unknown";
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
