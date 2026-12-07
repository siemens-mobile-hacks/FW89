/* SPDX-License-Identifier: MIT */
/* The S75 panel strap's decision table (doc/hw/display.md fact 40), every combination. */
#include <stdio.h>

#include "../lib/check.h"
#include "panel.h"

int main(void) {
	/* Index: bit 0 CS1 with CD and D0 low, bit 1 with CD high, bit 2 with D0 high. */
	static const enum panel_kind want[8] = {
	        PANEL_KIND_UNKNOWN,  /* 000: the emulator */
	        PANEL_KIND_UNKNOWN,  /* 100 */
	        PANEL_KIND_LR38826A, /* 010: CS1 follows CD */
	        PANEL_KIND_UNKNOWN,  /* 110 */
	        PANEL_KIND_PCF8882,  /* 001: CS1 follows D0 */
	        PANEL_KIND_UNKNOWN,  /* 101 */
	        PANEL_KIND_LR38826A, /* 011 */
	        PANEL_KIND_SSD1286,  /* 111: CS1 pulled high */
	};

	for (unsigned int bits = 0; bits < 8; bits++)
		CHECK_INT(panel_from_strap(bits), want[bits]);
	CHECK_STR(panel_kind_name(PANEL_KIND_SSD1286), "ssd1286");
	CHECK_STR(panel_kind_name(PANEL_KIND_LR38826A), "lr38826a");
	CHECK_STR(panel_kind_name(PANEL_KIND_PCF8882), "pcf8882");
	CHECK_STR(panel_kind_name(PANEL_KIND_UNKNOWN), "unknown");
	return check_result("panel_detect");
}
