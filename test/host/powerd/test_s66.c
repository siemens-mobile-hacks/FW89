/* SPDX-License-Identifier: MIT */
/* Measured S66 conversion and display cases from doc/hw/sgold-s66-power.md; the board temperature
 * and the charging tick's samples (doc/hw/sgold-s66-charging.md). */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <board.h>
#include <hal/charge_tick.h>
#include <hal/os.h>
#include <hal/sgold_adc.h>
#include <hal/stm.h>
#include <platform/power.h>

#include "eelite.h"
#include "sgold_gauge.h"

static uint16_t adc;
static int failure;
static struct fw89_board board = {.phone = FW89_PHONE_S66, .eelite = 0xa0fe0000u};
static uint8_t block[20];

const struct fw89_board *fw89_board(void) {
	return &board;
}

int hal_s66_battery_adc(uint16_t *code) {
	*code = adc;
	return failure;
}

static int temp_calls, zero; /* the ADC's zero offset */
static uint32_t stm_us;

int hal_s66_temperature_adc(uint16_t *normal, uint16_t *inverted) {
	temp_calls++;
	*normal = (uint16_t)(0x95d + zero);
	*inverted = (uint16_t)(0x6a3 + zero);
	return failure;
}

uint32_t hal_stm_us(void) {
	return stm_us;
}

static int log_lines, warnings;

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	if (strstr(fmt, "light by battery voltage"))
		return;
	assert(strstr(fmt, "adc offset"));
	log_lines++;
	warnings += level == HAL_LOG_WARN;
}

/* A battery of true_code on an ADC that is `by` codes off, 6 s after the last reading. */
static int read_off(int by, int true_code) {
	struct power_battery bat;
	stm_us += 6000000;
	zero = by;
	adc = (uint16_t)(true_code + by);
	assert(power_battery_read(&bat) == 0);
	return bat.mv;
}

static struct hal_charge_sample ticks[10];
static unsigned tick_n;

unsigned int hal_charge_tick_samples(struct hal_charge_sample *out, unsigned int max,
        unsigned int *lost) {
	unsigned int n = tick_n < max ? tick_n : max;
	for (unsigned int i = 0; i < n; i++)
		out[i] = ticks[i];
	tick_n -= n;
	memmove(ticks, ticks + n, tick_n * sizeof(*ticks));
	*lost = 1;
	return n;
}

void vibra_load(const uint8_t *region, uint32_t size) {
	assert((uintptr_t)region == 0xa0fe0000 && size == 0x20000);
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *out) {
	/* The clean M65v58 dump's shape: only the keypad and the third light follow the battery. */
	static const uint8_t light[20] = {100, 100, 100, 100, 100, 100, 60, 44, 33, 26, 100, 60, 44, 33, 26,
	        100, 100, 100, 100, 100};
	assert((uintptr_t)region == 0xa0fe0000 && size == 0x20000 && (id == 67 || id == 0x8D));
	if (id == 0x8D) {
		*out = (struct eelite_block){.data = light, .size = sizeof(light)};
		return 0;
	}
	*out = (struct eelite_block){.data = block, .size = sizeof(block)};
	return failure;
}

static void put(unsigned int off, uint16_t value) {
	block[off] = (uint8_t)value;
	block[off + 1] = (uint8_t)(value >> 8);
}

/* What the stock takes off once its cycle has settled (doc/hw/sgold-s66-charging.md fact 19, by
 * tools/re/charge_compare.py): two thirds of the offset. */
static void test_offset(void) {
	static const int off[] = {0, 10, -10, 30, -30, 45, -45, 200, -200};
	int before = temp_calls;
	assert(read_off(0, 3563) == 4129);
	assert(temp_calls == before + 4);
	for (unsigned int i = 0; i < sizeof(off) / sizeof(off[0]); i++) {
		int o = off[i], stock = o * 2 / 3;
		stock = stock > 30 ? 30 : stock < -30 ? -30 : stock;
		for (int code = 3300; code < 3600; code += 7) {
			zero = 0;
			int real = 4202 + (code - 3588) * 1005 / 344;
			int stocks = 4202 + (code + o - stock - 3588) * 1005 / 344;
			int mv = read_off(o, code);
			/* Never lower than the stock reads it, nor than it is while the offset is one the
			   stock corrects: so never charged further, never empty too early. */
			assert(mv >= stocks);
			if (o >= -30)
				assert(mv >= real);
			assert(mv <= (stocks > real ? stocks : real) + 3);
		}
	}
	/* 4200 mV at the worst offset the stock corrects: 87 mV too low without it. */
	assert(read_off(-30, 3588) == 4202);
	/* The level, the alert and the switch-off come from the same reading. */
	assert(sgold_percent(read_off(-30, 3383)) == 5 && sgold_percent(read_off(0, 3383)) == 5);
	assert(sgold_percent(read_off(-30, 3455)) == 55 && sgold_percent(read_off(10, 3455)) >= 55);

	/* The charging tick's samples get it too. */
	assert(read_off(-30, 3455) == 3814);
	struct power_tick_sample smp;
	unsigned int lost;
	ticks[0] = (struct hal_charge_sample){.normal = 3455 - 30};
	tick_n = 1;
	assert(power_tick_samples(&smp, 1, &lost) == 1 && smp.mv == 3814);

	/* Measured again every 5 s only; a failed conversion keeps the last one. */
	before = temp_calls;
	struct power_battery bat;
	adc = 3425;
	zero = 0;
	stm_us += 4000000;
	assert(power_battery_read(&bat) == 0 && bat.mv == 3814 && temp_calls == before);

	/* Logged once, then only when it moves; a warning beyond what the stock corrects. */
	log_lines = warnings = 0;
	read_off(-30, 3455);
	read_off(-29, 3455);
	assert(log_lines == 0);
	read_off(0, 3455);
	assert(log_lines == 1 && warnings == 0);
	read_off(40, 3455);
	assert(log_lines == 2 && warnings == 1);
	read_off(0, 3455);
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
	const struct power_light_scale *s = power_light_scale();
	assert(power_light_percent(s->display, 3700) == 100);
	assert(power_light_percent(s->keypad, 3500) == 100 && power_light_percent(s->keypad, 3700) == 80);
	assert(power_light_percent(s->keypad, 3900) == 60 && power_light_percent(s->keypad, 5200) == 26);
	/* Simulate a busy bank on subsequent powerd startup and samples. */
	put(4, 0);
	failure = -EIO;
	assert(power_init() == 0);
	/* No offset yet: no reading, so no charging either. */
	ticks[0] = (struct hal_charge_sample){.normal = 3455};
	tick_n = 1;
	struct power_tick_sample early;
	unsigned int none;
	assert(power_tick_samples(&early, 1, &none) == 1 && early.mv == -1);
	assert(power_battery_read(&bat) == -EIO);
	assert(log_lines == 0);
	failure = 0;
	static const struct {
		uint16_t code, mv, pct;
	} cases[] = {{3346, 3495, 0}, {3383, 3604, 5}, {3455, 3814, 55}, {3489, 3913, 75},
	        {3563, 4129, 100}};
	for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		adc = cases[i].code;
		assert(power_battery_read(&bat) == 0);
		assert(bat.calibrated && bat.normal == adc && bat.mv == cases[i].mv);
		assert(sgold_percent(bat.mv) == cases[i].pct);
	}
	/* As SGOLD2's line, for `fw89 power-info`: the same millivolts to the gain's rounding. */
	struct power_calibration line;
	power_calibration_get(&line);
	assert(line.found && line.version == 0 && line.gain == 2921 && line.offset == 6280);
	assert(sgold_percent(3550) == 1 && sgold_percent(3676) == 15 && sgold_percent(4096) == 100);
	for (int mv = 2000; mv < 5000; mv++)
		assert(sgold_percent(mv) <= sgold_percent(mv + 1) && sgold_percent(mv + 1) <= 100);
	/* The ME75's voltages (tools/boardgen/r65_stock.py), which rise once on the way down. */
	static const uint16_t me75[SGOLD_LEVELS] = {4189, 4126, 4087, 4049, 3998, 3972, 3940, 3928, 3883,
	        3864, 3857, 3844, 3812, 3806, 3812, 3793, 3774, 3761, 3736, 3723, 3723, 3723, 3723, 3710,
	        3704, 3678, 3653, 3608, 3550};
	sgold_gauge_use(me75);
	assert(sgold_percent(4126) == 100 && sgold_percent(4125) == 95 && sgold_percent(3800) == 30);
	assert(sgold_percent(3812) == 45 && sgold_percent(3811) == 30 && sgold_percent(3807) == 30);
	assert(sgold_percent(3722) == 6 && sgold_percent(3600) == 1 && sgold_percent(3549) == 0);
	sgold_gauge_use(NULL);
	assert(sgold_percent(3800) == 50);
	assert(log_lines == 1);
	test_offset();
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

	/* The shared reader drains at most eight per pass. Check the last partial batch too. */
	struct power_tick_sample batch[10];
	for (unsigned i = 0; i < 10; ++i)
		ticks[i] = (struct hal_charge_sample){.tick = i, .normal = 3455, .burst = i == 8};
	tick_n = 10;
	assert(power_tick_samples(batch, 9, &lost) == 9 && lost == 2);
	for (unsigned i = 0; i < 9; ++i)
		assert(batch[i].tick == i && batch[i].mv == 3814 && batch[i].burst == (i == 8));
	assert(power_tick_samples(batch, 1, NULL) == 1 && batch[0].tick == 9);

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
	/* A phone without a board: no EELITE known. */
	board.eelite = 0;
	assert(power_init() == -ENODEV);
	return 0;
}
