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

	/* EL71/E71 (doc/hw/display.md fact 69): index cd d0 d1, 1 = CS1 follows that pin. */
	static const struct {
		unsigned int type_28, type_2d, sub;
	} el71[8] = {
	        {2, 2, 1}, /* none follows: the emulator */
	        {2, 2, 0}, /* d1 */
	        {2, 2, 2}, /* d0 */
	        {3, 3, 3}, /* d0 d1 */
	        {1, 3, 3}, /* cd */
	        {1, 3, 2}, /* cd d1 */
	        {1, 3, 1}, /* cd d0 */
	        {1, 3, 0}, /* cd d0 d1 */
	};
	for (unsigned int i = 0; i < 8; i++) {
		/* Following: low with the pin low, high with it high (pair 0b10). */
		unsigned int bits = (i & 4u ? 2u : 0u) | (i & 2u ? 2u << 2 : 0u) | (i & 1u ? 2u << 4 : 0u);
		struct el71_panel p28 = el71_panel_from_strap(bits, true);
		struct el71_panel p2d = el71_panel_from_strap(bits, false);

		CHECK_INT(p28.type, el71[i].type_28);
		CHECK_INT(p2d.type, el71[i].type_2d);
		CHECK_INT(p28.sub, el71[i].sub);
		CHECK_INT(p2d.sub, el71[i].sub);
	}
	/* Stuck high (11) or inverted (01) is not following. */
	CHECK_INT(el71_panel_from_strap(0x3F, true).type, EL71_PANEL_JBT6K71);
	CHECK_INT(el71_panel_from_strap(0x15, true).sub, 1);
	CHECK_STR(el71_panel_name(EL71_PANEL_JBT6K71), "jbt6k71");
	CHECK_STR(el71_panel_name(EL71_PANEL_L5F30007T), "l5f30007t");
	CHECK_STR(el71_panel_name(EL71_PANEL_PD161971A), "pd161971a");
	return check_result("panel_detect");
}
