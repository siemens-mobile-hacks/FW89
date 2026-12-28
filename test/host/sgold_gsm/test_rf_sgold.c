/* SPDX-License-Identifier: MIT */
/* The SGOLD's transceivers (hal/src/rf/rf_sgold.c): which one the strap and the board name, their
 * telegrams against the stocks' (doc/hw/gsm-l1-sgold.md), and the pins and supplies of a start that
 * fails. */
#include <errno.h>
#include <string.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/rf.h>
#include <hal/sgold.h>
#include <hal/tpu.h>

#include "check.h"

static struct fw89_board board;
static uint32_t pins[HAL_GPIO_PINS];
static bool strap, supply_on, supply_hitachi;
static int supply_error;
static int strobe;

const struct fw89_board *fw89_board(void) {
	return &board;
}
void hal_gpio_config(unsigned int pin, uint32_t config) {
	pins[pin] = config;
}
bool hal_gpio_read(unsigned int pin) {
	return pin == 71 ? strap : (pins[pin] & HAL_GPIO_HIGH) != 0;
}
void hal_gpio_write(unsigned int pin, bool high) {
	pins[pin] = (pins[pin] & ~HAL_GPIO_HIGH) | (high ? HAL_GPIO_HIGH : 0);
}
void hal_tpu_strobe(bool high) {
	strobe = high ? 1 : -1;
}
void hal_msleep(uint32_t ms) {
	(void)ms;
}
void hal_udelay(uint32_t us) {
	CHECK_INT(us, 1000);
}
int hal_sgold_pmic_rf(bool on, bool hitachi) {
	supply_on = on;
	supply_hitachi = hitachi;
	return supply_error;
}

static void detect(bool pmb, bool hd155165, enum hal_rf_chip expected) {
	strap = pmb;
	board.rf_hd155165 = hd155165;
	pins[71] = pins[48] = HAL_GPIO_OUTPUT;
	hal_rf_detect();
	CHECK_INT(hal_rf_chip(), expected);
	/* Both are inputs: the strap is another chip's output on a wrong guess. */
	CHECK_INT(pins[71], HAL_GPIO_MANUAL);
	CHECK_INT(pins[48], HAL_GPIO_MANUAL);
}

/* The stocks write the level again with every RF initialisation. */
static void check_strobe(int level) {
	struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS];

	strobe = 0;
	(void)hal_rf_init_telegrams(slots);
	CHECK_INT(strobe, level);
}

static void test_pmb6270(void) {
	detect(true, true, HAL_RF_PMB6270);
	check_strobe(-1);
	CHECK_INT(hal_rf_transmit(HAL_RF_DCS1800, 512), 0x6E46E0);
	CHECK_INT(hal_rf_second(HAL_RF_DCS1800, 512, true), 0x35C1C2);
	CHECK_INT(hal_rf_transmit(HAL_RF_GSM900, 50), 0xB13B10);
	CHECK_INT(hal_rf_second(HAL_RF_GSM900, 50, true), 0x2DC532);
	CHECK_INT(hal_rf_transmit(HAL_RF_PCS1900, 512), 0x95A950);
	CHECK_INT(hal_rf_second(HAL_RF_PCS1900, 512, true), 0x3DC722);
	/* No channel, and a band no phone with this chip has: the telegram that switches it off. */
	CHECK_INT(hal_rf_transmit(HAL_RF_GSM850, 128), hal_rf_end());
	CHECK_INT(hal_rf_second(HAL_RF_GSM850, 128, true), hal_rf_end());
	CHECK_INT(hal_rf_transmit(HAL_RF_DCS1800, 100), hal_rf_end());
	CHECK_INT(hal_rf_end(), 0x0048B2);
	CHECK_INT(hal_rf_end_bytes(), 3);
	CHECK_INT(hal_rf_gain_in(HAL_RF_GSM900, hal_rf_gain_initial()), 0x0008D4);
	CHECK_INT(hal_rf_gain_in(HAL_RF_GSM900, 0x40 | 13), 0x0029E4);
	/* No step beyond the chip's. */
	CHECK_INT(hal_rf_gain_in(HAL_RF_GSM900, 0x40 | 63), 0x0029E4);
}

static void test_hitachi(void) {
	struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS];

	for (int bp = 0; bp < 2; bp++) {
		detect(false, bp, bp ? HAL_RF_HD155165 : HAL_RF_HD155155);
		CHECK_INT(hal_rf_gain_in(HAL_RF_GSM900, hal_rf_gain_initial()), 0x00CA);
		/* The amplifier's bit is another one in the HD155155's low bands. */
		CHECK_INT(hal_rf_gain_in(HAL_RF_GSM900, 20), bp ? 0x04CA : 0x02CA);
		CHECK_INT(hal_rf_gain_in(HAL_RF_DCS1800, 20), 0x04CA);
		CHECK_INT(hal_rf_gain_in(HAL_RF_DCS1800, 0x80 | 63), 2 | 45 << 3);
		CHECK_INT(hal_rf_end(), 0x04);
		CHECK_INT(hal_rf_end_bytes(), 1);
		CHECK_INT(hal_rf_init_telegrams(slots), bp ? 10 : 8);
		check_strobe(1);
		CHECK_INT(hal_rf_receive(HAL_RF_GSM850, 128, HAL_RF_MODE_RX), 0x0C3E89);
		CHECK_INT(hal_rf_transmit(HAL_RF_GSM850, 128), 0x046A49);
		CHECK_INT(hal_rf_receive(HAL_RF_GSM850, 205, HAL_RF_MODE_RX), bp ? 0x0C51C9 : 0x2C51C9);
		CHECK_INT(hal_rf_transmit(HAL_RF_GSM900, 200), hal_rf_end());
		CHECK_INT(hal_rf_second(HAL_RF_GSM900, 1, false), bp ? 0 : 0x000602);
	}
}

static bool second_supply(void) {
	CHECK((pins[50] & (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT)) == (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT));
	return pins[50] & HAL_GPIO_HIGH;
}

/* The second supply is off with the HD155155, on with the HD155165BP, and goes with the PMB6270's receiver. */
static void test_power(void) {
	static const struct {
		bool pmb, hd155165, second, switched;
		enum hal_rf_chip chip;
	} CASES[] = {{false, false, false, false, HAL_RF_HD155155}, {false, true, true, false, HAL_RF_HD155165},
	        {true, false, true, true, HAL_RF_PMB6270}, {true, true, true, true, HAL_RF_PMB6270}};

	for (unsigned int i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
		detect(CASES[i].pmb, CASES[i].hd155165, CASES[i].chip);
		CHECK_INT(hal_rf_board_init(), 0);
		CHECK(supply_on && supply_hitachi == !CASES[i].pmb);
		CHECK_INT(second_supply(), CASES[i].second);
		CHECK_INT(hal_rf_board_power(false), CASES[i].switched);
		CHECK_INT(second_supply(), CASES[i].second && !CASES[i].switched);
		CHECK_INT(hal_rf_board_power(true), CASES[i].switched);
		CHECK_INT(second_supply(), CASES[i].second);
		hal_rf_board_stop();
		CHECK(!supply_on && !second_supply());
		supply_error = -EIO;
		CHECK_INT(hal_rf_board_init(), -EIO);
		CHECK(!supply_on && !second_supply());
		supply_error = 0;
	}
}

int main(void) {
	test_pmb6270();
	test_hitachi();
	test_power();
	return check_result("test_rf_sgold");
}
