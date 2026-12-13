/* SPDX-License-Identifier: MIT */
/* Measured S66 conversion and display cases from doc/hw/sgold-s66-power.md. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <board.h>
#include <hal/sgold_adc.h>
#include <platform/power.h>

#include "eelite.h"
#include "sgold_gauge.h"

static uint16_t adc;
static int failure;
static struct fw89_board board = {.phone = FW89_PHONE_S66};
static uint8_t block[20];

const struct fw89_board *fw89_board(void) {
	return &board;
}

int hal_s66_battery_adc(uint16_t *code) {
	*code = adc;
	return failure;
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *out) {
	assert((uintptr_t)region == 0xa0fe0000 && size == 0x20000 && id == 67);
	*out = (struct eelite_block){.data = block, .size = sizeof(block)};
	return failure;
}

static void put(unsigned int off, uint16_t value) {
	block[off] = (uint8_t)value;
	block[off + 1] = (uint8_t)(value >> 8);
}

int main(void) {
	struct power_battery bat;
	assert(power_battery_read(&bat) == -ENODEV);
	assert(power_init() == -EINVAL);
	failure = -ENOENT;
	assert(power_init() == -ENOENT);
	failure = 0;
	put(0, 3244);
	put(2, 4202);
	put(4, 3244);
	put(6, 1005);
	assert(power_init() == -EINVAL);
	put(4, 3588);
	assert(power_init() == 0);
	/* Simulate a busy bank on subsequent powerd startup and samples. */
	put(4, 0);
	failure = -EIO;
	assert(power_init() == 0);
	failure = 0;
	static const struct {
		uint16_t code, mv, pct;
	} cases[] = {{3346, 3495, 0}, {3383, 3604, 5}, {3455, 3814, 55}, {3489, 3913, 75},
	        {3563, 4129, 100}};
	for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		adc = cases[i].code;
		assert(power_battery_read(&bat) == 0);
		assert(bat.calibrated && bat.normal == adc && bat.mv == cases[i].mv);
		assert(s66_percent(bat.mv) == cases[i].pct);
	}
	assert(s66_percent(3550) == 1 && s66_percent(3676) == 15 && s66_percent(4096) == 100);
	for (int mv = 2000; mv < 5000; mv++)
		assert(s66_percent(mv) <= s66_percent(mv + 1) && s66_percent(mv + 1) <= 100);
	adc = 0;
	assert(power_battery_read(&bat) == -ERANGE);
	failure = -ETIMEDOUT;
	assert(power_battery_read(&bat) == -ETIMEDOUT);
	board.phone = FW89_PHONE_S75;
	assert(power_init() == -ENODEV);
	return 0;
}
