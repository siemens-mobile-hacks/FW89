/* SPDX-License-Identifier: MIT */
/*
 * FW89's crash sound (doc/hw/pmic.md "Crash sound", facts 37-41; decisions.md D101). The stock's
 * fatal exit sets the key-click generator once: AMPLIFIER_GAIN_2 = 0x24 (tone level 0),
 * TONE_CONTROL = 0x5F (modulation 2, duration 31), MONO_CONTROL = 0x08. FW89 keeps the level and
 * gain, so it is as loud, but uses modulation 1 and duration 15 and clicks twice, 150 ms apart.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/wdt.h>
#include <peripheral/pmic/D1094XX.h>

#define LEVEL_GAIN 0x24u /* the stock's: tone level 0, gain 0x24 */
#define TONE       ((1u << D1094XX_TONE_CONTROL_MODULATION_SHIFT) | 15u)
#define CLICK      D1094XX_MONO_CONTROL_KEY_CLICK_EN
#define GAP_US     150000u

const struct hal_pmic_beep_step hal_pmic_crash_beep_steps[] = {
        {D1094XX_AMPLIFIER_GAIN_2, LEVEL_GAIN, 0},
        {D1094XX_TONE_CONTROL, TONE, 0},
        {D1094XX_MONO_CONTROL, 0x00, 0},
        {D1094XX_MONO_CONTROL, CLICK, GAP_US},
        {D1094XX_MONO_CONTROL, 0x00, 0},
        {D1094XX_MONO_CONTROL, CLICK, GAP_US},
};
const unsigned int hal_pmic_crash_beep_nsteps =
        sizeof(hal_pmic_crash_beep_steps) / sizeof(hal_pmic_crash_beep_steps[0]);

#ifndef FW89_RAMBOOT
/* Busy-waits in 10 ms slices, serving the PMIC watchdog under its lease policy. */
static void panic_wait(uint32_t us) {
	while (us > 0) {
		uint32_t slice = us < 10000u ? us : 10000u;

		hal_udelay(slice);
		us -= slice;
		hal_pmic_wdt_poll();
	}
}
#endif

int hal_pmic_crash_beep(bool panic) {
#ifdef FW89_RAMBOOT
	(void)panic;
	return -EPERM;
#else
	int first = 0;

	for (unsigned int i = 0; i < hal_pmic_crash_beep_nsteps; i++) {
		const struct hal_pmic_beep_step *s = &hal_pmic_crash_beep_steps[i];
		int ret = panic ? hal_i2c_write_reg_panic(FW89_BOARD_PMIC_I2C_ADDR, s->reg, s->value)
		                : hal_pmic_write(s->reg, s->value);

		if (ret < 0 && first == 0)
			first = ret;
		if (s->wait_us == 0)
			continue;
		if (panic)
			panic_wait(s->wait_us);
		else
			hal_msleep((s->wait_us + 999u) / 1000u);
	}
	return first;
#endif
}
