/* SPDX-License-Identifier: MIT */
/*
 * The PMIC writes RAM-boot images may make: registers FW89 writes, with only the values the stock
 * firmware writes to them on the same phone (doc/hw/pmic-stock-writes.md; doc/ramboot.md,
 * "PMIC allow-list"). test/host/tools/test_ramboot.py checks this list against that table.
 * CHARGE_CONTROL (0x10) is not listed: RAM-boot images never touch charging (D38).
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>

#include "pmic-allow.h"

/* reg may be written with lo, lo + step, ... up to hi. */
struct allow {
	uint8_t reg, lo, hi, step;
};

#define ONE(r, v)            {(r), (v), (v), 1}
#define RANGE(r, lo, hi)     {(r), (lo), (hi), 1}
#define EVERY(r, lo, hi, st) {(r), (lo), (hi), (st)}

static const struct allow allowed[] = {
        /* Charger interrupt masks at start (charging.md fact 5). */
        ONE(D1094XX_IRQ_MASK_1, 0x0A),
        ONE(D1094XX_IRQ_MASK_2, 0x40),
        /* Supplies: audio regulator A on, and the switch-off value. */
        ONE(D1094XX_SUPPLY_ENABLE_1, 0x0D),
        ONE(D1094XX_SUPPLY_ENABLE_1, 0x1D),
        ONE(D1094XX_SUPPLY_MODE, 0x06),
#if defined(FW89_BOARD_S75) || defined(FW89_BOARD_S68)
        /* VREG1's and the step-down's modes, the stock's boot value; the EL71's never writes it. */
        ONE(D1094XX_SUPPLY_CONTROL_1, 0xFF),
        /* The rest of their boot image near the supplies, only on `fw89 sim pmic-stock`
         * (sim.md fact 20). */
        ONE(D1094XX_SUPPLY_ENABLE_2, 0x09),
        ONE(0x0D, 0x00),
        ONE(D1094XX_POWER, 0x10),
#endif
        /*
         * The radio's rails, the stock's sequence on all three phones (gsm-l1-rf.md fact 3; traced
         * on a network start and with no network, pmic-stock-writes.md S-RF): VRF1, then VRF2, at
         * 2.85 V with VRF3 at level 1. The SIM's supply is SUPPLY_ENABLE_1's 0x0D above.
         */
        ONE(D1094XX_RF_VOLTAGE, 0x12),
        ONE(D1094XX_RF_VOLTAGE, 0x1A),
        ONE(D1094XX_RF_ENABLE, 0x01),
        ONE(D1094XX_RF_ENABLE, 0x03),
        /*
         * Backlight (display.md facts 33-35): every PWM value of the stock's fade. The boost
         * values on the S75 only through boost_allowed().
         */
        ONE(D1094XX_LIGHT_ENABLE, 0x07),
        ONE(D1094XX_LIGHT_CONTROL, 0x3A),
#ifndef FW89_BOARD_S75
        ONE(D1094XX_LIGHT_ENABLE, 0x05),
        ONE(D1094XX_LIGHT_CONTROL, 0x3E),
#endif
#if defined(FW89_BOARD_S75) || defined(FW89_BOARD_S68)
        RANGE(D1094XX_LIGHT_PWM1, 0x00, 0x28),
        ONE(D1094XX_LIGHT_PWM1, 0x40),
        RANGE(D1094XX_LIGHT_PWM2, 0x00, 0x28),
        ONE(D1094XX_LIGHT_PWM2, 0x40),
#else
        RANGE(D1094XX_LIGHT_PWM1, 0x00, 0x40),
        RANGE(D1094XX_LIGHT_PWM2, 0x00, 0x40),
#endif
        /* Audio: the boot mutes, playback start and stop. */
        ONE(D1094XX_AMPLIFIER_GAIN_0, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_1, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_2, 0x79),
        ONE(D1094XX_AMPLIFIER_GAIN_3, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_6, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_9, 0x39),
        ONE(D1094XX_STEREO_MODE, 0x03),
        ONE(D1094XX_I2S_RX_CONTROL, 0x72),
        ONE(D1094XX_DAC_CONTROL, 0x00),
        ONE(D1094XX_DAC_CONTROL, 0x72),
        ONE(D1094XX_SWITCH_MUX_4, 0x00),
        ONE(D1094XX_SWITCH_MUX_4, 0x03),
        ONE(D1094XX_MONO_CONTROL, 0x00),
        ONE(D1094XX_STEREO_CONTROL, 0x00),
        ONE(D1094XX_ADC_CONTROL, 0x00),
        ONE(D1094XX_PP_AMPLIFIER_1, 0x00),
        ONE(D1094XX_PP_AMPLIFIER_2, 0x00),
        ONE(D1094XX_PP_ROUTE_1, 0x00),
        ONE(D1094XX_PP_ROUTE_2, 0x00),
        ONE(D1094XX_MUX_INPUT, 0x00),
        ONE(D1094XX_SWITCH_MUX_1, 0x00),
        ONE(D1094XX_SWITCH_MUX_2, 0x00),
        ONE(D1094XX_SWITCH_MUX_3, 0x00),
        ONE(D1094XX_SWITCH_MUX_5, 0x00),
        ONE(D1094XX_AMPLIFIER_GAIN_4_5, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_4_5, 0xB9),
        ONE(D1094XX_AMPLIFIER_GAIN_7_8, 0x39),
        ONE(D1094XX_AMPLIFIER_GAIN_7_8, 0xB9),
        ONE(D1094XX_SAMPLE_RATE, 0x60),
        ONE(D1094XX_SAMPLE_RATE, 0x70),
        ONE(D1094XX_SAMPLE_RATE, 0x80),
#if defined(FW89_BOARD_S68)
        /* The stock S68 keeps DAC_CONTROL at 0x72 for stereo, and its headset values were seen
         * only in boot tones, not in playback (pmic-stock-writes.md, S-S68). */
        ONE(D1094XX_MONO_CONTROL, 0x02),
        /* Loudspeaker steps 2-16. */
        EVERY(D1094XX_AMPLIFIER_GAIN_4_5, 0x84, 0xA0, 2),
        ONE(D1094XX_POWER, 0x14),
#else
        /* Stereo: dsp-audio-s75.md fact 16, dsp-audio-el71.md fact 49. */
        ONE(D1094XX_DAC_CONTROL, 0x70),
#endif
#if defined(FW89_BOARD_S75)
        ONE(D1094XX_I2S_TX_CONTROL, 0x72),
        ONE(D1094XX_MONO_CONTROL, 0x01),
        /* Loudspeaker steps 2-16. */
        EVERY(D1094XX_AMPLIFIER_GAIN_4_5, 0x87, 0xA3, 2),
#elif !defined(FW89_BOARD_S68)
        ONE(D1094XX_MONO_CONTROL, 0x02),
        /* Loudspeaker steps 2-16 (dsp-audio-el71.md fact 38). */
        EVERY(D1094XX_AMPLIFIER_GAIN_4_5, 0x88, 0x98, 2),
        RANGE(D1094XX_AMPLIFIER_GAIN_4_5, 0x82, 0x87),
        /* Headset (facts 35, 39, 49): its mono and stereo route and steps 2-16. */
        ONE(D1094XX_SWITCH_MUX_5, 0x0C),
        ONE(D1094XX_STEREO_CONTROL, 0x22),
        ONE(D1094XX_STEREO_CONTROL, 0x01),
        EVERY(D1094XX_AMPLIFIER_GAIN_7_8, 0x91, 0xAD, 2),
        /* The switch-off request (pmic.md fact 13); the S75 never writes POWER (fact 14). */
        ONE(D1094XX_POWER, 0x14),
#endif
};

bool hal_pmic_id_allowed(uint8_t id) {
	uint8_t signature = id & 0x87u;

	return signature == 0x85u || signature == 0x05u;
}

/*
 * The S75's stock backlight-on values start VBOOST, which also feeds its flash LED (board-s75.md
 * facts 45-47): allowed only while the W2182 holds the LED off (D46).
 */
static bool boost_allowed(uint8_t reg, uint8_t value) {
#ifdef FW89_BOARD_S75
	if ((reg == D1094XX_LIGHT_ENABLE && value == 0x05) ||
	        (reg == D1094XX_LIGHT_CONTROL && value == 0x3E))
		return hal_w2182_flash_held_off();
#else
	(void)reg;
	(void)value;
#endif
	return false;
}

bool hal_pmic_allowed(uint8_t reg, uint8_t value) {
	if (boost_allowed(reg, value))
		return true;
	for (unsigned i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		const struct allow *a = &allowed[i];

		if (a->reg == reg && value >= a->lo && value <= a->hi && (value - a->lo) % a->step == 0)
			return true;
	}
	return false;
}
