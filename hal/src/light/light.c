/* SPDX-License-Identifier: MIT */
/*
 * Display backlight through the D1094's light block. The register writes are the stock
 * firmware's on both phones (doc/hw/display.md, "Backlight"): LIGHT_CONTROL's LED2 output is
 * EXTBOOST_EN, which enables the boost converter for the LED anodes, and LIGHT_PWM1 sinks the
 * display backlight, and LIGHT_PWM2 the keypad light with the same value (doc/hw/display.md fact
 * 34; pmic-stock-writes.md: 0x13 as 0x12 on the EL71, E71, S75 and S68).
 *
 * The boost converter also needs not both VSIM1CTRL and LED_FL_OFF high; FW89 drives LED_FL_OFF
 * low as a GPIO, where the stock firmware hands the pin to the TPU (T_OUT0) at level low.
 *
 * VBOOST also feeds the camera flash LED and the slider LED. On the EL71 their switches are SGOLD2
 * pins, put in the stock's rest state (output low) before the boost can start; the stock later
 * hands LED_FL_TRIG to ALT4 at level low (doc/hw/board-el71.md facts 51, 52, 63). On the S75 the
 * flash LED's switch is the W2182's GPIO3: the boost starts only while hal/w2182 verifies its
 * requested level (D46, doc/hw/board-s75.md facts 45-47).
 *
 * The E71 has no external boost: VBOOST comes from the D1094's own step-up (BOOST_OUT driving
 * V1376), switched by SUPPLY_ENABLE_2's VBOOST_EN, and LED2 is unconnected. The stock E71v45
 * writes 07 = 0D before the PWM and 07 = 09 after the fade, never LIGHT_CONTROL
 * (doc/hw/board-e71.md facts 1-3).
 *
 * Which of the two, the interlock and the pins on VBOOST are board data (doc/hw/backlight.md,
 * boards/<board>.toml [light]): the EL71 and E71 stocks share one handler that picks the path by
 * a per-build constant (fact 2), so the path follows the detected board.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/light.h>
#include <hal/i2c.h>
#include <stdatomic.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#define ENABLE_ALL \
	(D1094XX_LIGHT_ENABLE_LED1_EN | D1094XX_LIGHT_ENABLE_LED2_EN | D1094XX_LIGHT_ENABLE_LED3_EN)
#define ENABLE_ON (D1094XX_LIGHT_ENABLE_LED1_EN | D1094XX_LIGHT_ENABLE_LED3_EN)
/* The stock's values for this PMIC type (doc/hw/pmic.md fact 28): 0x3A and 0x3E for types 2, 3. */
#define CONTROL_IDLE  (hal_pmic_stock()->light_idle)
#define CONTROL_BOOST (hal_pmic_stock()->light_boost)

#define OUT_LOW (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW)

static bool on, initialized;
static atomic_bool torch;
static bool keypad_off; /* hal_light_keypad(false) */
static uint8_t keypad_level;

static uint8_t keypad_pwm(void) {
	return keypad_off ? 0 : keypad_level;
}

#define SUPPLY2_IDLE  0x09u
#define SUPPLY2_BOOST (SUPPLY2_IDLE | D1094XX_SUPPLY_ENABLE_2_VBOOST_EN)

static bool internal_boost(void) {
	return fw89_board()->light_boost == FW89_LIGHT_BOOST_VBOOST;
}

/* FW89's own: lets a lit backlight drain VBOOST's capacitor before the sinks are switched off. */
#define BOOST_DRAIN_MS 20u

/* The converter's settling time before the light block loads it: the stock sleeps 2 ticks, 5-9 ms
 * (doc/hw/backlight.md fact 13). */
#define BOOST_SETTLE_MS 9u

static int boost_off(void) {
	static const uint8_t pwm_off[][2] = {
	        {D1094XX_LIGHT_PWM1, 0},
	        {D1094XX_LIGHT_PWM2, 0},
	};
	uint8_t control = 0;
	int ret = hal_pmic_init();

	on = false;
	if (ret == 0 && internal_boost()) {
		/* The stock's order: the sinks, then the step-up. */
		ret = hal_pmic_write_seq(pwm_off, sizeof(pwm_off) / sizeof(pwm_off[0]));
		if (ret == 0)
			ret = hal_pmic_write(D1094XX_SUPPLY_ENABLE_2, SUPPLY2_IDLE);
		if (ret == 0)
			ret = hal_pmic_read(D1094XX_SUPPLY_ENABLE_2, &control);
		if (ret == 0 && (control & D1094XX_SUPPLY_ENABLE_2_VBOOST_EN))
			ret = -EIO;
		if (ret < 0)
			hal_log(HAL_LOG_ERR, "light: boost not confirmed off (%d, SUPPLY_ENABLE_2 0x%02x)", ret,
			        control);
		return ret;
	}
	if (ret == 0)
		ret = hal_pmic_write(D1094XX_LIGHT_CONTROL, CONTROL_IDLE);
	if (ret == 0) {
		hal_msleep(BOOST_DRAIN_MS);
		ret = hal_pmic_write_seq(pwm_off, sizeof(pwm_off) / sizeof(pwm_off[0]));
	}
	if (ret == 0)
		ret = hal_pmic_read(D1094XX_LIGHT_CONTROL, &control);
	if (ret == 0 && (control & D1094XX_LIGHT_CONTROL_LED2_EN))
		ret = -EIO;
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "light: boost not confirmed off (%d, LIGHT_CONTROL 0x%02x)", ret,
		        control);
	return ret;
}

bool hal_light_torch_on(void) {
	return torch;
}

int hal_light_boost_off(void) {
	int ret = boost_off();
#ifdef FW89_GPIO_LED_FL_EN
	if (torch && fw89_board()->light_torch == FW89_LIGHT_TORCH_GPIO)
		GPIO_PIN(FW89_GPIO_LED_FL_EN) = OUT_LOW;
#endif
	torch = false;
	return ret;
}

static int steady_switch(bool enable) {
	if (fw89_board()->light_torch == FW89_LIGHT_TORCH_W2182)
		return hal_w2182_torch(enable);
#ifdef FW89_GPIO_LED_FL_EN
	GPIO_PIN(FW89_GPIO_LED_FL_EN) = OUT_LOW | (enable ? GPIO_DATA_HIGH : 0);
	return 0;
#else
	return -ENODEV;
#endif
}

int hal_light_torch(bool enable) {
	if (!initialized || fw89_board()->light_torch == FW89_LIGHT_TORCH_NONE)
		return -ENODEV;
	if (enable == torch)
		return 0;
	/* Stock order: steady switch first on startup, last on shutdown. */
	if (!enable) {
		int ret = on ? 0 : boost_off();
		int gate = steady_switch(false);
		torch = false;
		return ret ? ret : gate;
	}
	torch = true; /* A panic during the switch must cut the supply too. */
	int ret = steady_switch(true);
	if (ret) {
		torch = false;
		return ret;
	}
	if (on)
		return 0;
	ret = hal_pmic_write(D1094XX_LIGHT_ENABLE, ENABLE_ALL);
	if (!ret)
		ret = hal_pmic_write(D1094XX_LIGHT_CONTROL, CONTROL_BOOST);
	if (!ret) {
		hal_msleep(BOOST_SETTLE_MS);
		ret = hal_pmic_write(D1094XX_LIGHT_ENABLE, ENABLE_ON);
	}
	if (ret)
		(void)hal_light_torch(false);
	return ret;
}

/* A crash can interrupt a panel transfer. Cut the S75 supply without touching the bus. */
void hal_light_crash_off(void) {
	if (!torch)
		return;
#ifdef FW89_GPIO_LED_FL_EN
	if (fw89_board()->light_torch == FW89_LIGHT_TORCH_GPIO) {
		GPIO_PIN(FW89_GPIO_LED_FL_EN) = OUT_LOW;
		return;
	}
#endif
	(void)hal_i2c_write_reg_panic(FW89_BOARD_PMIC_I2C_ADDR, D1094XX_LIGHT_CONTROL, CONTROL_IDLE);
}

int hal_light_init(void) {
	/* Before the gate pins: LED_FL_OFF low could enable a boost the stock left running. */
	int ret = hal_light_boost_off();

	if (ret < 0)
		return ret;
	/* After hal_light_boost_off() read the identification: CONTROL_IDLE depends on its type. */
	const uint8_t regs[][2] = {
	        {D1094XX_LIGHT_ENABLE, ENABLE_ALL},
	        {D1094XX_LIGHT_PWM1, 0},
	        {D1094XX_LIGHT_PWM2, 0},
	        {D1094XX_LIGHT_CONTROL, CONTROL_IDLE},
	};
	const struct fw89_board *board = fw89_board();
	for (unsigned int i = 0; i < board->light_rest_lows; i++)
		GPIO_PIN(board->light_rest_low[i]) = OUT_LOW;
	GPIO_PIN(FW89_GPIO_LED_FL_OFF) = OUT_LOW;
	on = false;
	ret = hal_pmic_write_seq(regs, sizeof(regs) / sizeof(regs[0]));
	initialized = ret == 0;
	return ret;
}

int hal_light_display(unsigned int pwm) {
	return hal_light_levels(pwm, pwm);
}

/* The owner's S75 has read PWM1 back without bit 3 (0x28 as 0x20, 0x08 as 0): at 0x08 the screen
 * stayed dark. DISPLAY goes in once more, then the lowest level that doesn't need the low bits.
 * *LEVEL: what the PMIC has in the end; 0 is -EIO. Levels below 8 are the end of the fade. */
#define LEVEL_LOWEST    0x08u
#define LEVEL_HIGH_BITS 0x10u

static int display_held(unsigned int display, uint8_t *level) {
	const uint8_t again[] = {(uint8_t)display, LEVEL_HIGH_BITS};
	int ret = hal_pmic_read(D1094XX_LIGHT_PWM1, level);

	if (display < LEVEL_LOWEST)
		return ret;
	for (unsigned int i = 0; !ret && !*level && i < 2; i++) {
		ret = hal_pmic_write(D1094XX_LIGHT_PWM1, again[i]);
		if (!ret)
			ret = hal_pmic_read(D1094XX_LIGHT_PWM1, level);
	}
	return ret ? ret : *level ? 0 : -EIO;
}

int hal_light_levels(unsigned int display, unsigned int keypad) {
	const uint8_t light_off[][2] = {
	        {D1094XX_LIGHT_PWM1, 0},
	        {D1094XX_LIGHT_CONTROL, CONTROL_IDLE},
	        {D1094XX_LIGHT_PWM2, 0},
	};

	if (display > HAL_LIGHT_PWM_MAX || keypad > HAL_LIGHT_PWM_MAX)
		return -EINVAL;
	if (display == 0 && torch) {
		static const uint8_t dark[][2] = {
		        {D1094XX_LIGHT_PWM1, 0},
		        {D1094XX_LIGHT_PWM2, 0},
		};
		on = false;
		return hal_pmic_write_seq(dark, 2);
	}
	if (display == 0 && internal_boost()) {
		const uint8_t e71_off[][2] = {
		        {D1094XX_LIGHT_PWM1, 0},
		        {D1094XX_SUPPLY_ENABLE_2, SUPPLY2_IDLE},
		        {D1094XX_LIGHT_PWM2, 0},
		};

		on = false;
		return hal_pmic_write_seq(e71_off, sizeof(e71_off) / sizeof(e71_off[0]));
	}
	if (display == 0) {
		on = false;
		return hal_pmic_write_seq(light_off, sizeof(light_off) / sizeof(light_off[0]));
	}
	if (fw89_board()->light_interlock == FW89_LIGHT_INTERLOCK_W2182_FLASH &&
	        !hal_w2182_boost_safe()) {
		static bool logged;

		if (on) {
			/* Not expected: the chip was powered down under a running boost. */
			on = false;
			hal_pmic_write_seq(light_off, sizeof(light_off) / sizeof(light_off[0]));
		}
		if (!logged)
			hal_log(HAL_LOG_ERR, "light: boost refused: W2182 LED state unverified");
		logged = true;
		if (!initialized)
			return -ENODEV;
		/* The level alone lights nothing: the LEDs' anodes are on VBOOST. */
		int ret = hal_pmic_write(D1094XX_LIGHT_PWM1, (uint8_t)display);
		return ret < 0 ? ret : -EPERM;
	}
	keypad_level = (uint8_t)keypad;
	/* After a failed write the light block's state is unknown: the next call runs the whole
	   on sequence, whatever the level. */
	if (on || torch) {
		int ret = hal_pmic_write(D1094XX_LIGHT_PWM1, (uint8_t)display);

		if (ret == 0)
			ret = hal_pmic_write(D1094XX_LIGHT_PWM2, keypad_pwm());
		if (!ret && !torch && fw89_board()->light_interlock == FW89_LIGHT_INTERLOCK_W2182_FLASH) {
			uint8_t level = 0;
			ret = display_held(display, &level);
			if (ret)
				hal_log(HAL_LOG_ERR, "light: level error=%d wanted=%02x", ret, display);
		}

		on = ret == 0;
		return ret;
	}
	if (!initialized)
		return -ENODEV;

	int ret = internal_boost() ? 0 : hal_pmic_write(D1094XX_LIGHT_PWM1, (uint8_t)display);
	if (ret == 0)
		ret = hal_pmic_write(D1094XX_LIGHT_ENABLE, ENABLE_ALL);
	if (ret == 0)
		ret = internal_boost() ? hal_pmic_write(D1094XX_SUPPLY_ENABLE_2, SUPPLY2_BOOST)
		                       : hal_pmic_write(D1094XX_LIGHT_CONTROL, CONTROL_BOOST);
	if (ret == 0) {
		hal_msleep(BOOST_SETTLE_MS);
		ret = hal_pmic_write(D1094XX_LIGHT_ENABLE, ENABLE_ON);
	}
	if (ret == 0 && internal_boost()) {
		hal_msleep(BOOST_SETTLE_MS);
		ret = hal_pmic_write(D1094XX_LIGHT_PWM1, (uint8_t)display);
	}
	if (ret == 0)
		ret = hal_pmic_write(D1094XX_LIGHT_PWM2, keypad_pwm());
	if (!ret && fw89_board()->light_interlock == FW89_LIGHT_INTERLOCK_W2182_FLASH) {
		/* On S75 check the wake separately from the requested policy level.
		 * A failed check leaves on clear for powerd's full sequence retry. */
		uint8_t control = 0, level = 0;
		ret = hal_pmic_read(D1094XX_LIGHT_CONTROL, &control);
		if (!ret && !(control & D1094XX_LIGHT_CONTROL_LED2_EN))
			ret = -EIO;
		if (!ret)
			ret = display_held(display, &level);
		if (ret)
			hal_log(HAL_LOG_ERR, "light: wake error=%d control=%02x pwm=%02x wanted=%02x", ret,
			        control, level, display);
		else if (level != display)
			hal_log(HAL_LOG_WARN, "light: on at pwm=%02x, wanted=%02x", level, display);
	}
	on = ret == 0;
	return ret;
}

int hal_light_keypad(bool follow) {
	if (keypad_off == !follow)
		return 0;
	keypad_off = !follow;
	if (!on)
		return 0;
	int ret = hal_pmic_write(D1094XX_LIGHT_PWM2, keypad_pwm());
	on = ret == 0;
	return ret;
}
