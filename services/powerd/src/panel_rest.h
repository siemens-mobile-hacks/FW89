/* SPDX-License-Identifier: MIT */
/*
 * When the SGOLD stocks reduce the panel: the light is off and the main screen in front for that
 * phone's time. Either ending puts it back at once (doc/hw/sgold-small-panels.md "The panel's
 * reduced mode").
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct panel_rest {
	bool waiting, reduced;
	uint32_t since;
};

/* True: reduced has changed, and the panel is to follow. */
static inline bool panel_rest_step(
        struct panel_rest *r, bool dark_main, uint32_t wait_ms, uint32_t now_ms) {
	bool was = r->reduced;
	if (!dark_main) {
		r->waiting = r->reduced = false;
	} else {
		if (!r->waiting) {
			r->waiting = true;
			r->since = now_ms;
		}
		r->reduced = now_ms - r->since >= wait_ms;
	}
	return r->reduced != was;
}
