/* SPDX-License-Identifier: MIT */
/* EL71, E71, S75, S68: the board's regions, a restart. */
#include <string.h>

#include <board.h>
#include <hal/board.h>
#include <hal/light.h>
#include <hal/os.h>
#include <hal/usart.h>
#include <hal/wdt.h>

#include "boot-internal.h"
#include "phone.h"

#define TRIES 3

uint32_t updater_reset_busap, updater_reset_record;

bool phone_begin(const struct updater_request *req) {
	updater_reset_busap = req->reset_busap;
	updater_reset_record = req->reset_record;
	return true;
}

uint32_t phone_end(void) {
	return fw89_board()->apps_min;
}

bool phone_writable(uint32_t addr, uint32_t size) {
	const struct fw89_board *b = fw89_board();

	if (!size || addr < FW89_FLASH_FW_START || addr >= phone_end() || size > phone_end() - addr)
		return false;
	for (unsigned i = 0; i < b->region_count; i++) {
		const struct fw89_board_region *r = &b->regions[i];
		if (strcmp(r->name, "fw") && strncmp(r->name, "apps", 4) &&
		        addr < r->start + r->size && r->start < addr + size)
			return false;
	}
	return !(b->exit_size && addr < b->exit_start + b->exit_size && b->exit_start < addr + size);
}

bool phone_chip(const struct hal_cfi_chip *c) {
	(void)c;
	return true;
}

void phone_writing(void) {
	/* From here on the phone doesn't return to a stock firmware. */
	updater_reset_record = 0;
}

_Noreturn void phone_leave(void) {
	int ret = 0;

	/* As power_restart(): the boost must be off before the reset frees the pins on it. */
	for (unsigned i = 0; i < TRIES; i++)
		if ((ret = hal_light_boost_off()) == 0)
			break;
	if (ret < 0) {
		hal_log(HAL_LOG_INFO, "updater: boost not confirmed off, switching off");
		hal_usart0_flush();
		hal_pmic_wdt_force_off(true);
	}
	hal_log(HAL_LOG_INFO, "updater: restart");
	hal_usart0_flush();
	hal_scu_reset();
	for (;;)
		;
}
