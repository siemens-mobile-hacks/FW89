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

/* Register 0x0A bits 1 and 2, as the stock sets them before audio (doc/hw/pmic.md); the bsp named
   them audio regulator modes before dcbb44a and SIM regulator voltages since. */
#define AUDIO_MODES (D1094XX_SUPPLY_VOLTAGE_2_VSIMREGA | D1094XX_SUPPLY_VOLTAGE_2_VSIMREGB)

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
		ret = hal_pmic_update(D1094XX_SUPPLY_VOLTAGE_2, AUDIO_MODES, AUDIO_MODES);
	return ret;
}
