/* SPDX-License-Identifier: MIT */
/* The SGOLD phones (S66, S65 and the others of the sgold-132x176 image): what the flash layout FW89
 * found leaves to an update, and their restart. */
#include <string.h>

#include <board.h>
#include <hal/os.h>
#include <hal/usart.h>
#include <hal/wdt.h>
#include <platform/display.h>
#include <platform/updater_runs.h>

#include "phone.h"

static uint32_t runs[UPDATER_SGOLD_RUNS][2];
static unsigned nruns;

bool phone_begin(const struct updater_request *req) {
	for (unsigned i = 0; i < FW89_SGOLD_MAPS; i++) {
		const struct fw89_sgold_map *m = &fw89_sgold_maps[i];
		if (strncmp(m->name, req->layout, sizeof(req->layout)))
			continue;
		nruns = updater_sgold_runs(m, runs);
		hal_cfi_sgold_update(!strncmp(m->name, "a", 2));
		return true;
	}
	return false;
}

uint32_t phone_end(void) {
	return nruns ? runs[nruns - 1][1] : 0;
}

bool phone_writable(uint32_t addr, uint32_t size) {
	return updater_in_runs((const uint32_t(*)[2])runs, nruns, addr, size);
}

bool phone_chip(const struct hal_cfi_chip *c) {
	return hal_cfi_sgold_die(c);
}

void phone_writing(void) {
}

/* As platform/power/sgold_power.c's power_restart(). */
_Noreturn void phone_leave(void) {
	hal_log(HAL_LOG_INFO, "updater: restart");
	display_backlight_set(0);
	display_off();
	hal_usart0_flush();
	hal_scu_reset();
}
