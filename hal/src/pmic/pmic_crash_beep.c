/* SPDX-License-Identifier: MIT */
/* Crash melody on the PMIC ringer and ordinary key clicks (doc/hw/pmic.md "Crash sound"). */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/ringin.h>
#include <peripheral/pmic/D1094XX.h>

/* The stock's key press (fact 39; pmic-stock-writes.md): tone level 1, modulation 3, duration 7. */
#define KEY_GAIN 0x62u
#define KEY_TONE ((3u << D1094XX_TONE_CONTROL_MODULATION_SHIFT) | 7u)

#ifndef FW89_RAMBOOT
static int write_reg(bool panic, uint8_t reg, uint8_t value) {
	return panic ? hal_i2c_write_reg_panic(FW89_BOARD_PMIC_I2C_ADDR, reg, value)
	             : hal_pmic_write(reg, value);
}

#endif

int hal_pmic_crash_beep(bool panic) {
#ifdef FW89_RAMBOOT
	(void)panic;
	return -EPERM;
#else
	uint8_t gain = 0x39, mono = 0;
	int ret;

	if (!panic) {
		if (hal_ringin_held())
			return -EBUSY;
		ret = hal_pmic_read(D1094XX_AMPLIFIER_GAIN_0, &gain);
		if (!ret)
			ret = hal_pmic_read(D1094XX_MONO_CONTROL, &mono);
		if (ret)
			return ret;
	}
	ret = hal_ringin_hold();
	if (ret)
		return ret;
	/* Mute before switching the speaker to RINGIN (doc/hw/srt.md, facts 14-15). */
	ret = write_reg(panic, D1094XX_AMPLIFIER_GAIN_0, 0x39);
	if (!ret)
		ret = write_reg(panic, D1094XX_MONO_CONTROL, D1094XX_MONO_CONTROL_RINGIN);
	if (!ret)
		ret = write_reg(panic, D1094XX_AMPLIFIER_GAIN_0, HAL_RINGIN_CRASH_GAIN);
	if (!ret)
		hal_ringin_crash(panic);
	hal_ringin_note(0);
	int route = write_reg(panic, D1094XX_MONO_CONTROL, mono);
	int level = write_reg(panic, D1094XX_AMPLIFIER_GAIN_0, gain);
	hal_ringin_release();
	return ret ? ret : route ? route : level;
#endif
}

int hal_pmic_key_click(void) {
	uint8_t mono;
	int ret = hal_pmic_read(D1094XX_MONO_CONTROL, &mono);

	if (ret < 0)
		return ret;
	/* The stock writes the whole register with its routing as it is (0x08, 0x0A over playback). */
	const uint8_t writes[][2] = {
	        {D1094XX_AMPLIFIER_GAIN_2, KEY_GAIN},
	        {D1094XX_TONE_CONTROL, KEY_TONE},
	        {D1094XX_MONO_CONTROL, (uint8_t)(mono | D1094XX_MONO_CONTROL_KEY_CLICK_EN)},
	};
	for (unsigned int i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
		ret = hal_pmic_write(writes[i][0], writes[i][1]);
		if (ret < 0)
			return ret;
	}
	return 0;
}
