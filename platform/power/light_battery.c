/* SPDX-License-Identifier: MIT */
/* The light's share of its level by battery voltage, the same in every stock (doc/hw/backlight.md
 * fact 14). */
#include <string.h>

#include <platform/power.h>

#define LIGHT_FIRST_MV 3500
#define LIGHT_STEP_MV  400

bool power_light_scale_parse(const uint8_t *data, uint32_t size, struct power_light_scale *scale) {
	memset(scale, 100, sizeof(*scale));
	if (size < sizeof(*scale))
		return false;
	for (size_t i = 0; i < sizeof(*scale); i++)
		if (data[i] > 100)
			return false;
	memcpy(scale->display, data, POWER_LIGHT_STEPS);
	memcpy(scale->keypad, data + POWER_LIGHT_STEPS, POWER_LIGHT_STEPS);
	return true;
}

unsigned int power_light_percent(const uint8_t steps[POWER_LIGHT_STEPS], int mv) {
	int over = mv - LIGHT_FIRST_MV;
	if (over <= 0)
		return steps[0];
	int i = over / LIGHT_STEP_MV;
	if (i >= (int)POWER_LIGHT_STEPS - 1)
		return steps[POWER_LIGHT_STEPS - 1];
	return (unsigned int)(steps[i] + (steps[i + 1] - steps[i]) * (over % LIGHT_STEP_MV) / LIGHT_STEP_MV);
}
