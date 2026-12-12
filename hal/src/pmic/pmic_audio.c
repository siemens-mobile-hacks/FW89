/* SPDX-License-Identifier: MIT */
/*
 * D1094 audio block at start, as the stock firmware's boot leaves it (the facts named in
 * hal/pmic_audio.h). Everything after is the audio-routing script's (hal_pmic_script_write()).
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/pmic_audio.h>
#include <peripheral/pmic/D1094XX.h>

#define N(a) (sizeof(a) / sizeof((a)[0]))

#define AUDIO_MODES (D1094XX_SUPPLY_MODE_VAUDREGA_MODE | D1094XX_SUPPLY_MODE_VAUDREGB_MODE)

int hal_pmic_audio_init(void) {
	static const uint8_t muted[][2] = {
	        {D1094XX_AMPLIFIER_GAIN_0, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_1, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_2, 0x79},
	        {D1094XX_AMPLIFIER_GAIN_3, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_4_5, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_6, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_7_8, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_9, 0x39},
	        {D1094XX_STEREO_MODE, 0x03},
	};
	int ret = hal_pmic_init();

	if (ret == 0)
		ret = hal_pmic_write_seq(muted, N(muted));
	if (ret == 0)
		ret = hal_pmic_update(D1094XX_SUPPLY_MODE, AUDIO_MODES, AUDIO_MODES);
#ifdef FW89_RAMBOOT
	/*
	 * RAM boot writes only the stock's values: its whole SUPPLY_ENABLE_1 with bit 4 on (0x1D,
	 * doc/hw/pmic.md facts 4, 28). The read-modify-write below would keep the regulators the
	 * stock switches off and make a value the stock never writes.
	 */
	if (ret == 0)
		ret = hal_pmic_write(D1094XX_SUPPLY_ENABLE_1, hal_pmic_stock()->supplies_card_on);
#else
	if (ret == 0)
		ret = hal_pmic_update(D1094XX_SUPPLY_ENABLE_1, D1094XX_SUPPLY_ENABLE_1_VAUDREGA_EN,
		        D1094XX_SUPPLY_ENABLE_1_VAUDREGA_EN);
#endif
	return ret;
}
