/* SPDX-License-Identifier: MIT */
#include <stdbool.h>

#include <platform/display.h>

static volatile bool drawing;

void display_set_drawing(bool on) {
	drawing = on;
}

bool display_drawing(void) {
	return drawing;
}
