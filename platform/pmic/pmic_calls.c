/* SPDX-License-Identifier: MIT */
/* The PMIC requests that only the SGOLD2 phones' services make (doc/hw/pmic.md). */
#include <stdbool.h>
#include <stdint.h>

#include <hal/pmic.h>
#include <platform/pmic.h>

int pmic_stock_boot_rest(uint8_t before[3]) {
	return hal_pmic_stock_boot_rest(before);
}

int pmic_power_off(void) {
	return hal_pmic_power_off();
}

int pmic_crash_beep(void) {
	return hal_pmic_crash_beep(false);
}
