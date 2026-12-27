/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdint.h>
#include <fw89_vibra.h>
#include <hal/os.h>
#include <hal/vibra.h>
#include <platform/power.h>
#include <platform/vibra.h>

#include "eelite.h"

static struct vibra_cal cal;

void vibra_load(const uint8_t *region, uint32_t size) {
	struct eelite_block b;
	if (eelite_find(region, size, 147, &b) == 0 && vibra_parse(&cal, b.data, b.size))
		return;
	bool ok = vibra_parse(&cal, vibra_fallback, sizeof(vibra_fallback));
	hal_log(HAL_LOG_WARN, "vibra: EELITE 147 unavailable, %s", ok ? "ROM fallback" : "disabled");
}

bool power_vibra_init(void) {
	return hal_vibra_init();
}

unsigned power_vibra_least(void) {
	return cal.n ? 100u / cal.n : 1;
}

int power_vibra_codes(const uint8_t *strength, uint8_t *code, unsigned n) {
	struct power_temperature t;
	struct power_battery bat;
	bool read = false;
	int most = 0;

	if (!cal.n)
		return -ENODEV;
	for (unsigned i = 0; i < n; i++) {
		code[i] = 0;
		if (strength[i] < power_vibra_least())
			continue;
		if (!read && (power_temperature_read(&t) < 0 || power_battery_read(&bat) < 0))
			return -ENODATA;
		read = true;
		int c = vibra_code(&cal, strength[i], bat.mv, t.dk);
		if (c < 0)
			return c;
		code[i] = (uint8_t)c;
		if (c > most)
			most = c;
	}
	return most;
}

bool power_vibra_write(unsigned code) {
	return hal_vibra_write((uint8_t)code);
}
