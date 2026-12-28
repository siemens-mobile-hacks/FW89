/* SPDX-License-Identifier: MIT */
/*
 * hal/light (hal/src/light/light.c) on a fake PMIC whose writes can fail: every "on" after an
 * "off" or after a failed write must leave the light block lit as the stock's on sequence does
 * (doc/hw/display.md facts 33-35: PWM1 = level, LIGHT_ENABLE 07, LIGHT_CONTROL 3E, LIGHT_ENABLE
 * 05, PWM2 = level), also at the level it had before. On the S75 only while the W2182 holds the
 * flash LED off (D46). Built once per board.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <board.h>
#include <hal/light.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>

#include "../lib/check.h"

#define ENABLE  D1094XX_LIGHT_ENABLE
#define PWM1    D1094XX_LIGHT_PWM1
#define CONTROL D1094XX_LIGHT_CONTROL
#define SUPPLY2 D1094XX_SUPPLY_ENABLE_2
#define VBOOST  D1094XX_SUPPLY_ENABLE_2_VBOOST_EN

/* VBOOST from the PMIC's own step-up (the E71: doc/hw/board-e71.md facts 1, 2), as the
 * current descriptor says (doc/hw/backlight.md). */
static bool e71(void) {
	return fw89_board()->light_boost == FW89_LIGHT_BOOST_VBOOST;
}

static uint8_t pmic[256];
static uint32_t gpio[256];
static uint32_t other_mmio;
static int writes;
static int fail_in = -1;  /* the write after this many more fails (-1: none) */
static bool fail_applied; /* the failing write still reached the PMIC: a timeout after the end */
static bool held_off = true;
static bool fail_read, stuck_boost, drained, settled, settled_twice;
static uint8_t stuck_low; /* PWM1 bits that read back 0 */
static int lost;          /* the next writes to PWM1 lose those bits, then none */

volatile uint32_t *fake_mmio32(uint32_t addr) {
	uint32_t first = GPIO_BASE + 0x20;

	if (addr >= first && addr < first + sizeof(gpio))
		return &gpio[(addr - first) / 4];
	return &other_mmio;
}

int hal_pmic_init(void) {
	return 0;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	if (fail_read)
		return -ETIMEDOUT;
	*value = pmic[reg];
	if (reg == PWM1 && !lost)
		*value &= (uint8_t)~stuck_low;
	if (reg == CONTROL && stuck_boost)
		*value |= D1094XX_LIGHT_CONTROL_LED2_EN;
	if (reg == SUPPLY2 && stuck_boost)
		*value |= VBOOST;
	return 0;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	if (fail_in == 0) {
		fail_in = -1;
		if (fail_applied)
			pmic[reg] = value;
		return -ETIMEDOUT;
	}
	if (fail_in > 0)
		fail_in--;
	pmic[reg] = value;
	if (reg == PWM1 && lost > 0 && value) {
		lost--;
		pmic[reg] &= (uint8_t)~0x08;
	}
	writes++;
	return 0;
}

/* The emulator's and the owner's EL71 part 0x85, the stock's type 2 (doc/hw/pmic.md fact 16). */
const struct fw89_board_pmic_stock *hal_pmic_stock(void) {
	return hal_pmic_stock_for(2);
}

int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n) {
	for (size_t i = 0; i < n; i++) {
		int ret = hal_pmic_write(regs[i][0], regs[i][1]);
		if (ret < 0)
			return ret;
	}
	return 0;
}

static bool bridge_led;

int hal_w2182_torch(bool enable) {
	if (!held_off)
		return -EIO;
	bridge_led = enable;
	return 0;
}

bool hal_w2182_boost_safe(void) {
	return held_off;
}

void hal_msleep(uint32_t ms) {
	if (ms == 20 && pmic[CONTROL] == 0x3A && pmic[PWM1])
		drained = true;
	/* The stock's 2 ticks between the boost and its load (doc/hw/backlight.md fact 13), and on the
	   E71 again before the first level. */
	bool boost = e71() ? pmic[SUPPLY2] & VBOOST : pmic[CONTROL] == 0x3E;
	if (ms >= 9 && boost && pmic[ENABLE] == 0x07)
		settled = true;
	if (ms >= 9 && boost && pmic[ENABLE] == 0x05 && pmic[PWM1] == 0)
		settled_twice = true;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}

static bool lit(uint8_t pwm) {
	if (e71())
		return pmic[PWM1] == pwm && pmic[SUPPLY2] == 0x0D && pmic[ENABLE] == 0x05 &&
		       pmic[D1094XX_LIGHT_PWM2] == pwm;
	return pmic[PWM1] == pwm && pmic[CONTROL] == 0x3E && pmic[ENABLE] == 0x05 &&
	       pmic[D1094XX_LIGHT_PWM2] == pwm;
}

static bool dark(void) {
	if (e71())
		return pmic[PWM1] == 0 && !(pmic[SUPPLY2] & VBOOST) && !(pmic[CONTROL] & 0x04);
	return pmic[PWM1] == 0 && pmic[CONTROL] == 0x3A;
}

static void fail(int after, bool applied) {
	fail_in = after;
	fail_applied = applied;
}

static void test_on_off_on(void) {
	CHECK_INT(hal_light_init(), 0);
	CHECK(dark() && pmic[ENABLE] == 0x07);
	CHECK_INT(hal_light_display(8), 0);
	CHECK(lit(8));
	/* Dim to the same level: only the two levels (PWM1 and the keypad's PWM2). */
	writes = 0;
	CHECK_INT(hal_light_display(8), 0);
	CHECK_INT(writes, 2);
	CHECK(lit(8));
	CHECK_INT(hal_light_display(0), 0);
	CHECK(dark());
	CHECK_INT(pmic[D1094XX_LIGHT_PWM2], 0);
	/* The owner's case: off, then on at the level it had before. */
	writes = 0;
	CHECK_INT(hal_light_display(8), 0);
	CHECK_INT(writes, 5);
	CHECK(lit(8));
}

/* A write of the on sequence fails, applied or not: the next "on" runs the whole sequence. */
static void test_failed_on(void) {
	for (int at = 0; at < 5; at++) {
		for (int applied = 0; applied < 2; applied++) {
			CHECK_INT(hal_light_display(0), 0);
			fail(at, applied);
			CHECK_INT(hal_light_display(8), -ETIMEDOUT);
			writes = 0;
			CHECK_INT(hal_light_display(8), 0);
			if (!lit(8))
				fprintf(stderr, "write %d failed (applied %d): not lit after the next on\n", at,
				        applied);
			CHECK(lit(8));
			CHECK_INT(writes, 5);
		}
	}
}

/* A level change on a lit screen fails: the next call doesn't trust the cached state. */
static void test_failed_level(void) {
	CHECK_INT(hal_light_display(8), 0);
	fail(0, false);
	CHECK_INT(hal_light_display(16), -ETIMEDOUT);
	pmic[CONTROL] = 0x3A; /* whatever happened to the light block meanwhile */
	pmic[SUPPLY2] = 0x09;
	writes = 0;
	CHECK_INT(hal_light_display(16), 0);
	CHECK_INT(writes, 5);
	CHECK_INT(pmic[PWM1], 16);
}

static void test_failed_off(void) {
	for (int at = 0; at < 3; at++) {
		CHECK_INT(hal_light_display(8), 0);
		fail(at, false);
		CHECK_INT(hal_light_display(0), -ETIMEDOUT);
		CHECK_INT(hal_light_display(8), 0);
		CHECK(lit(8));
	}
}

#if FW89_IMAGE_HAS_W2182
/* D46: no boost without the W2182 holding the flash LED off; lit once it does. */
static void test_w2182_refused(void) {
	CHECK_INT(hal_light_display(0), 0);
	held_off = false;
	CHECK_INT(hal_light_display(8), -EPERM);
	CHECK(pmic[CONTROL] == 0x3A);
	held_off = true;
	CHECK_INT(hal_light_display(8), 0);
	CHECK(lit(8));
}

/* The S75 checks that the light came on. A level that reads back lower is lit, none is not. */
static void test_w2182_wake_check(void) {
	CHECK_INT(hal_light_display(0), 0);
	stuck_low = 0x08;
	CHECK_INT(hal_light_display(0x28), 0);
	writes = 0;
	CHECK_INT(hal_light_display(0x28), 0);
	CHECK_INT(writes, 2);
	/* At 8 that bit is the whole level: the next level up instead of a dark screen, at a wake and
	 * when the level changes; not at the end of the fade. */
	CHECK_INT(hal_light_display(0), 0);
	CHECK_INT(hal_light_display(8), 0);
	CHECK_INT(pmic[PWM1], 16);
	CHECK_INT(hal_light_display(0x28), 0);
	CHECK_INT(hal_light_display(8), 0);
	CHECK_INT(pmic[PWM1], 16);
	CHECK_INT(hal_light_display(3), 0);
	CHECK(lit(3));
	stuck_low = 0;
	/* Lost only by the first write, before the boost runs: written again. */
	CHECK_INT(hal_light_display(0), 0);
	lost = 1;
	CHECK_INT(hal_light_display(8), 0);
	CHECK(lit(8));
	/* Nothing holds: an error, and the next call runs the whole sequence. */
	CHECK_INT(hal_light_display(0), 0);
	stuck_low = 0xFF;
	CHECK_INT(hal_light_display(8), -EIO);
	stuck_low = 0;
	CHECK_INT(hal_light_display(8), 0);
	CHECK(lit(8));
}
#endif

/* The keypad dark under a closed slider: PWM2 stays 0 at any level, the display is as before. */
static void test_keypad(void) {
	const uint8_t pwm2 = D1094XX_LIGHT_PWM2;

	CHECK_INT(hal_light_init(), 0);
	CHECK_INT(hal_light_display(8), 0);
	CHECK_INT(hal_light_keypad(false), 0);
	CHECK(pmic[PWM1] == 8 && pmic[pwm2] == 0);
	CHECK_INT(hal_light_display(16), 0);
	CHECK(pmic[PWM1] == 16 && pmic[pwm2] == 0);
	CHECK_INT(hal_light_display(0), 0);
	CHECK_INT(hal_light_display(16), 0);
	CHECK(pmic[PWM1] == 16 && pmic[pwm2] == 0);
	CHECK_INT(hal_light_keypad(true), 0);
	CHECK_INT(pmic[PWM1], 16);
	/* While dark only the state changes. */
	CHECK_INT(hal_light_display(0), 0);
	writes = 0;
	CHECK_INT(hal_light_keypad(false), 0);
	CHECK_INT(hal_light_keypad(true), 0);
	CHECK_INT(writes, 0);
	/* A failed write: the next level runs the whole on sequence. */
	CHECK_INT(hal_light_display(8), 0);
	fail(0, false);
	CHECK_INT(hal_light_keypad(false), -ETIMEDOUT);
	CHECK_INT(hal_light_keypad(true), 0);
	CHECK_INT(hal_light_display(8), 0);
	CHECK(lit(8));
}

static void test_boost_off(void) {
	for (int at = 0; at < 3; at++) {
		CHECK_INT(hal_light_display(8), 0);
		fail(at, false);
		CHECK_INT(hal_light_boost_off(), -ETIMEDOUT);
	}
	fail_read = true;
	CHECK_INT(hal_light_boost_off(), -ETIMEDOUT);
	fail_read = false;
	stuck_boost = true;
	CHECK_INT(hal_light_boost_off(), -EIO);
	stuck_boost = false;

	CHECK_INT(hal_light_display(8), 0);
	drained = false;
	CHECK_INT(hal_light_boost_off(), 0);
	CHECK((drained || e71()) && dark() && pmic[D1094XX_LIGHT_PWM2] == 0);
}

/* The pins on VBOOST are output low once the light block is set up (the board's [light]). */
static void test_rest_low(void) {
	const struct fw89_board *board = fw89_board();

	for (unsigned int i = 0; i < 256; i++)
		gpio[i] = 0xFFFFFFFFu;
	CHECK(hal_light_init() == 0);
	for (unsigned int i = 0; i < board->light_rest_lows; i++)
		CHECK(gpio[board->light_rest_low[i]] == (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW));
	CHECK(gpio[FW89_GPIO_LED_FL_OFF] == (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW));
}

static void test_settle(void) {
	CHECK_INT(hal_light_display(0), 0);
	settled = settled_twice = false;
	CHECK_INT(hal_light_display(8), 0);
	CHECK(settled && settled_twice == e71());
	settled = false;
	CHECK_INT(hal_light_levels(16, 5), 0);
	CHECK(!settled && pmic[PWM1] == 16 && pmic[D1094XX_LIGHT_PWM2] == 5);
	CHECK_INT(hal_light_display(0), 0);
}

/* A board wired with the other step-up (a hardware change, or a revision of the phone) gets the
 * other path from its descriptor alone, and never the first one's enable. */
static void test_other_path(void) {
	struct fw89_board other = *fw89_board();
	const struct fw89_board *saved = fw89_board();

	other.light_boost = e71() ? FW89_LIGHT_BOOST_LED2 : FW89_LIGHT_BOOST_VBOOST;
	other.light_interlock = FW89_LIGHT_INTERLOCK_NONE;
	fw89_board_set(&other);
	for (unsigned int i = 0; i < 256; i++)
		pmic[i] = 0;
	pmic[SUPPLY2] = 0x09;
	CHECK(hal_light_init() == 0);
	CHECK(hal_light_display(0x40) == 0);
	CHECK(lit(0x40));
	if (e71())
		CHECK(!(pmic[CONTROL] & D1094XX_LIGHT_CONTROL_LED2_EN));
	else
		CHECK(!(pmic[SUPPLY2] & VBOOST));
	CHECK(hal_light_display(0) == 0);
	CHECK(dark());
	fw89_board_set(saved);
	CHECK(hal_light_init() == 0);
}

int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value) {
	CHECK_INT(addr, FW89_BOARD_PMIC_I2C_ADDR);
	return hal_pmic_write(reg, value);
}

static void check_switch(bool enable) {
	CHECK_INT(hal_light_torch_on(), enable);
	if (fw89_board()->light_torch == FW89_LIGHT_TORCH_W2182)
		CHECK_INT(bridge_led, enable);
#ifdef FW89_GPIO_LED_FL_EN
	else {
		CHECK_INT(gpio[FW89_GPIO_LED_FL_EN], enable ? 0x700 : 0x500);
		CHECK_INT(gpio[FW89_GPIO_LED_FL_TRIG], 0x500);
	}
#endif
}

static void test_torch(void) {
	CHECK_INT(hal_light_init(), 0);
	if (fw89_board()->light_torch == FW89_LIGHT_TORCH_NONE) {
		int before = writes;
		CHECK_INT(hal_light_torch(true), -ENODEV);
		CHECK_INT(writes, before);
		return;
	}
	for (unsigned order = 0; order < 4; order++) {
		if (order & 1)
			CHECK_INT(hal_light_display(32), 0);
		CHECK_INT(hal_light_torch(true), 0);
		check_switch(true);
		CHECK_INT(pmic[CONTROL], 0x3e);
		if (!(order & 1))
			CHECK_INT(hal_light_display(32), 0);
		CHECK(lit(32));
		if (order & 2) {
			CHECK_INT(hal_light_display(0), 0);
			CHECK_INT(pmic[PWM1], 0);
			CHECK_INT(pmic[D1094XX_LIGHT_PWM2], 0);
			CHECK_INT(pmic[CONTROL], 0x3e);
			check_switch(true);
			CHECK_INT(hal_light_torch(false), 0);
		} else {
			CHECK_INT(hal_light_torch(false), 0);
			CHECK(lit(32));
			CHECK_INT(hal_light_display(0), 0);
		}
		check_switch(false);
		CHECK(dark());
	}
	for (int i = 0; i < 3; i++) {
		fail_in = i;
		fail_applied = true;
		CHECK_INT(hal_light_torch(true), -ETIMEDOUT);
		check_switch(false);
		CHECK(dark());
	}
	CHECK_INT(hal_light_torch(true), 0);
	hal_light_crash_off();
	CHECK(fw89_board()->light_torch == FW89_LIGHT_TORCH_W2182 ? dark() : gpio[63] == 0x500);
	CHECK_INT(hal_light_torch(false), 0);
}

int main(void) {
	test_torch();
	test_on_off_on();
	test_failed_on();
	test_settle();
	test_failed_level();
	test_failed_off();
	test_keypad();
	test_boost_off();
#if FW89_IMAGE_HAS_W2182
	test_w2182_refused();
	test_w2182_wake_check();
#endif
	test_rest_low();
	test_other_path();
	return check_result("test_light");
}
