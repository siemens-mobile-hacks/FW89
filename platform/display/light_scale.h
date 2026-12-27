/* SPDX-License-Identifier: MIT */
#pragma once

/* What display_backlight_scale() leaves of a level (platform/display.h). */
struct light_scale {
	unsigned int display_cut, keypad_cut; /* percent off */
};

static inline bool light_scale_set(struct light_scale *s, unsigned int display, unsigned int keypad) {
	const struct light_scale next = {100 - display, 100 - keypad};
	bool changed = next.display_cut != s->display_cut || next.keypad_cut != s->keypad_cut;
	*s = next;
	return changed;
}

/* A light that is on never goes out by it. */
static inline unsigned int light_scaled(unsigned int pwm, unsigned int cut) {
	unsigned int out = pwm * (100 - cut) / 100;
	return pwm && !out ? 1 : out;
}
