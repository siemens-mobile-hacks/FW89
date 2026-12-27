/* SPDX-License-Identifier: MIT */
/*
 * The power audit (platform/power.h, `fw89 power audit`): the PMIC's supply, light, vibra and
 * amplifier registers and the board's power-relevant pins, read only. Registers whose read has a
 * side effect are left out: the interrupt status (0x01, 0x02), TURNOFF_REASON (0x05) and
 * CHARGE_STATUS (0x11; the stock unmasks an interrupt around it).
 */
#include <errno.h>
#include <stddef.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/pmic.h>
#include <platform/power.h>

static const struct {
	uint8_t reg;
	const char *name;
} regs[] = {
        {0x06, "SUPPLY_ENABLE_1"},
        {0x07, "SUPPLY_ENABLE_2"},
        {0x08, "RF_ENABLE"},
        {0x09, "SUPPLY_CONTROL_1"},
        {0x0A, "SUPPLY_MODE"},
        {0x0B, "RF_VOLTAGE"},
        {0x0C, "LIGHT_ENABLE"},
        {0x0D, "REG_0D"},
        {0x0E, "POWER"},
        {0x0F, "REG_0F"},
        {0x10, "CHARGE_CONTROL"},
        {0x12, "LIGHT_PWM1"},
        {0x13, "LIGHT_PWM2"},
        {0x14, "LIGHT_CONTROL"},
        /* 0x1D-0x1F differ between the bsp's reset dumps of different PMIC revisions. */
        {0x1D, "REG_1D"},
        {0x1E, "REG_1E"},
        {0x1F, "REG_1F"},
        {0x20, "DDPS_CONTROL"},
        {0x42, "MONO_CONTROL"},
        {0x43, "STEREO_CONTROL"},
        {0x47, "VIBRA"},
        {0x4D, "SWITCH_MUX_2"},
        {0x52, "DAC_CONTROL"},
        {0x58, "REG_58"},
        {0x5B, "I2S_RX_CONTROL"},
};

#define PIN(name) {FW89_GPIO_##name, #name}

static const struct {
	uint8_t pin;
	const char *name;
} pins[] = {
#ifdef FW89_GPIO_LED_FL_OFF
        PIN(LED_FL_OFF),
#endif
#ifdef FW89_GPIO_LED_FL_EN
        PIN(LED_FL_EN),
#endif
#ifdef FW89_GPIO_LED_FL_TRIG
        PIN(LED_FL_TRIG),
#endif
#ifdef FW89_GPIO_MM_EN
        PIN(MM_EN),
#endif
#ifdef FW89_GPIO_LIGHT_PWM3
        PIN(LIGHT_PWM3),
#endif
        PIN(PM_CHARGE_UC),
#ifdef FW89_GPIO_PM_RF2_EN
        PIN(PM_RF2_EN),
#endif
#ifdef FW89_GPIO_MMC_VCC_EN
        PIN(MMC_VCC_EN),
#endif
#ifdef FW89_GPIO_SERIAL_EN
        PIN(SERIAL_EN),
#endif
};

size_t power_audit_regs(struct power_audit_reg *out, size_t max) {
	size_t n = 0;

	for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]) && n < max; i++, n++) {
		uint8_t v = 0;
		int ret = hal_pmic_read(regs[i].reg, &v);

		out[n] = (struct power_audit_reg){regs[i].reg, regs[i].name, ret < 0 ? ret : v};
	}
	return n;
}

size_t power_audit_pins(struct power_audit_pin *out, size_t max) {
	size_t n = 0;

	for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]) && n < max; i++) {
		if (!fw89_board_has_gpio(pins[i].pin))
			continue;
		out[n++] = (struct power_audit_pin){pins[i].pin, pins[i].name,
		        hal_gpio_get_config(pins[i].pin), hal_gpio_read(pins[i].pin)};
	}
	return n;
}
