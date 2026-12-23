/* SPDX-License-Identifier: MIT */
/* Measured S66 conversion and display cases from doc/hw/sgold-s66-power.md; the board temperature
 * and the charging tick's samples (doc/hw/sgold-s66-charging.md). */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <board.h>
#include <hal/charge_tick.h>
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

static int temp_calls;

int hal_s66_temperature_adc(uint16_t *normal, uint16_t *inverted) {
	temp_calls++;
	*normal = 0x95d;
	*inverted = 0x6a3;
	return failure;
}

static struct hal_charge_sample ticks[3];
static unsigned tick_n;

unsigned int hal_charge_tick_samples(struct hal_charge_sample *out, unsigned int max,
        unsigned int *lost) {
	unsigned int n = tick_n < max ? tick_n : max;
	for (unsigned int i = 0; i < n; i++)
		out[i] = ticks[i];
	tick_n = 0;
	*lost = 1;
	return n;
}

void vibra_load(const uint8_t *region, uint32_t size) {
	assert((uintptr_t)region == 0xa0fe0000 && size == 0x20000);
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
	put(12, 1000); /* the board temperature's gain and offset */
	put(14, 0);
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
	/* The tick's samples through the same calibration; a failed or absurd conversion is -1. */
	ticks[0] = (struct hal_charge_sample){.tick = 7, .normal = 3455, .level = true,
	        .since_off = UINT32_MAX};
	ticks[1] = (struct hal_charge_sample){.tick = 8, .normal = 3489, .err = -EBUSY};
	ticks[2] = (struct hal_charge_sample){.tick = 9, .normal = 0, .since_off = 2};
	tick_n = 3;
	struct power_tick_sample smp[4];
	unsigned int lost = 0;
	assert(power_tick_samples(smp, 4, &lost) == 3 && lost == 1);
	assert(smp[0].mv == 3814 && smp[0].pulse && smp[0].tick == 7);
	assert(smp[1].mv == -1 && smp[2].mv == -1 && smp[2].since_off == 2);

	/* The image's table is used as built: tools/sgold/ntc.py checked its hash (D124). */
	struct power_temperature t;
	struct power_temperature_cal tc;
	power_temperature_cal_get(&tc);
	assert(tc.found && tc.gain == 1000 && tc.offset == 0);
	assert(power_temperature_status() == POWER_TEMP_OK);
	assert(power_ntc_address() != 0);
	assert(power_temperature_read(&t) == 0 && t.normal == 0x95d && t.code == 0x95d && t.dk == 2964);
	failure = -ETIMEDOUT;
	assert(power_temperature_read(&t) == -ETIMEDOUT);
	failure = 0;
	assert(temp_calls == 2);
	/* Without its entry: no calibration. */
	power_temperature_cal_parse_sgold(block, sizeof(block), 1, &tc);
	assert(!tc.found);
	put(12, 0xffff);
	power_temperature_cal_parse_sgold(block, sizeof(block), 0, &tc);
	assert(!tc.found);
	power_temperature_cal_parse_sgold(block, 18, 0, &tc);
	assert(!tc.found);

	adc = 0;
	assert(power_battery_read(&bat) == -ERANGE);
	failure = -ETIMEDOUT;
	assert(power_battery_read(&bat) == -ETIMEDOUT);
	/* The phones that share the S66's calibration block and bank. */
	board.phone = FW89_PHONE_S65;
	assert(power_init() == 0);
	board.phone = FW89_PHONE_CX70;
	assert(power_init() == 0);
	board.phone = FW89_PHONE_CX65;
	assert(power_init() == -ENODEV);
	board.phone = FW89_PHONE_S75;
	assert(power_init() == -ENODEV);
	return 0;
}
