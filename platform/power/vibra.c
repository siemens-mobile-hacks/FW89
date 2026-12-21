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

int power_vibra_drive(unsigned strength) {
	int code = 0;
	if (strength && !cal.n)
		return -ENODEV;
	if (strength && strength >= 100u / cal.n) {
		struct power_temperature t;
		struct power_battery bat;
		if (power_temperature_read(&t) < 0 || power_battery_read(&bat) < 0)
			return -ENODATA;
		code = vibra_code(&cal, strength, bat.mv, t.dk);
		if (code < 0)
			return code;
	}
	return hal_vibra_write(code) ? code : -EIO;
}
