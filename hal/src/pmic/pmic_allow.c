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
#include <hal/pmic.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>

#include "pmic-allow.h"

/* reg may be written with lo, lo + step, ... up to hi, on the phones in the mask (D84). */
struct allow {
	uint8_t reg, lo, hi, step;
	uint32_t phones;
};

#define PHONE(p)   (1u << FW89_PHONE_##p)
#define ALL_PHONES UINT32_MAX
#define ELKA_240   (PHONE(EL71) | PHONE(E71))
#define S75_C81    (PHONE(S75) | PHONE(C81))
#define S75_S68    (S75_C81 | PHONE(S68))
#define NOT_S75    (ELKA_240 | PHONE(S68))
#define EL71_S75   (PHONE(EL71) | S75_C81)
#define CLICK      (ELKA_240 | S75_S68)

#define ONE_ON(m, r, v)            {(r), (v), (v), 1, (m)}
#define RANGE_ON(m, r, lo, hi)     {(r), (lo), (hi), 1, (m)}
#define EVERY_ON(m, r, lo, hi, st) {(r), (lo), (hi), (st), (m)}
#define ONE(r, v)                  ONE_ON(ALL_PHONES, r, v)
#define RANGE(r, lo, hi)           RANGE_ON(ALL_PHONES, r, lo, hi)
#define EVERY(r, lo, hi, st)       EVERY_ON(ALL_PHONES, r, lo, hi, st)

/*
 * The values that are the same for every PMIC type (doc/hw/pmic.md facts 29, 30, 36). The ones
 * that depend on it come from hal_pmic_stock_for() in type_allowed().
 */
static const struct allow allowed[] = {
        /* Normal compensated levels only (doc/hw/vibra.md). */
        RANGE(D1094XX_VIBRA, 0, 84),
        /* BRF6150 reset on PMIC OUTPORT (pmic-stock-writes.md 0x58, board-e71.md fact 8). */
        ONE_ON(ELKA_240, D1094XX_OUTPORT_CONTROL, 0x02),
        ONE_ON(ELKA_240, D1094XX_OUTPORT_CONTROL, 0x06),
        /* Charger interrupt masks at start (charging.md fact 5). */
        ONE(D1094XX_IRQ_MASK_1, 0x0A),
        ONE(D1094XX_IRQ_MASK_2, 0x40),
        ONE(D1094XX_SUPPLY_VOLTAGE_2, 0x06),
        /* USBHS1, independent of the E71's VBOOST (doc/hw/usb.md). */
        ONE(D1094XX_SUPPLY_ENABLE_2, 0x09),
        ONE(D1094XX_SUPPLY_ENABLE_2, 0x0B),
        /* E71 backlight step-up, VBOOST_EN (board-e71.md fact 2). */
        ONE_ON(PHONE(E71), D1094XX_SUPPLY_ENABLE_2, 0x0D),
        ONE_ON(PHONE(E71), D1094XX_SUPPLY_ENABLE_2, 0x0F),
        /* The S75's, S68's and C81's rest of their boot image near the supplies, only on `fw89 sim
         * pmic-stock` (sim.md fact 20; the same image for every type, pmic.md fact 36). */
        ONE_ON(S75_S68, 0x0D, 0x00),
        ONE_ON(S75_S68, D1094XX_POWER, 0x10),
        /*
         * The radio's rails, the stock's sequence on all three phones (gsm-l1-rf.md fact 3; traced
         * on a network start and with no network, pmic-stock-writes.md S-RF): VRF1, then VRF2.
         * RF_VOLTAGE's values depend on the type.
         */
        ONE(D1094XX_SUPPLY_ENABLE_3, 0x01),
        ONE(D1094XX_SUPPLY_ENABLE_3, 0x03),
        /*
         * Backlight (display.md facts 33-35): every PWM value of the stock's fade. The boost
         * values on the S75 and C81 only through boost_allowed().
         */
        ONE(D1094XX_LIGHT_ENABLE, 0x07),
        ONE_ON(NOT_S75, D1094XX_LIGHT_ENABLE, 0x05),
        RANGE_ON(S75_S68, D1094XX_LIGHT_PWM1, 0x00, 0x28),
        ONE_ON(S75_S68, D1094XX_LIGHT_PWM1, 0x40),
        RANGE_ON(S75_S68, D1094XX_LIGHT_PWM2, 0x00, 0x28),
        ONE_ON(S75_S68, D1094XX_LIGHT_PWM2, 0x40),
        RANGE_ON(ELKA_240, D1094XX_LIGHT_PWM1, 0x00, 0x40),
        RANGE_ON(ELKA_240, D1094XX_LIGHT_PWM2, 0x00, 0x40),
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
        /* The stock S68 keeps DAC_CONTROL at 0x72 for stereo, and its headset values were seen
         * only in boot tones, not in playback (pmic-stock-writes.md, S-S68). */
        ONE_ON(PHONE(S68), D1094XX_MONO_CONTROL, 0x02),
        /* S68 loudspeaker steps 2-16. */
        EVERY_ON(PHONE(S68), D1094XX_AMPLIFIER_GAIN_4_5, 0x84, 0xA0, 2),
        ONE_ON(PHONE(S68), D1094XX_POWER, 0x14),
        /* Stereo: dsp-audio-s75.md fact 16, dsp-audio-el71.md fact 49. */
        ONE_ON(EL71_S75, D1094XX_DAC_CONTROL, 0x70),
        ONE_ON(S75_C81, D1094XX_I2S_TX_CONTROL, 0x72),
        ONE_ON(S75_C81, D1094XX_MONO_CONTROL, 0x01),
        /* The S75's loudspeaker steps 2-16, the C81's too (board-c81.md fact 31). */
        EVERY_ON(S75_C81, D1094XX_AMPLIFIER_GAIN_4_5, 0x87, 0xA3, 2),
        ONE_ON(PHONE(EL71), D1094XX_MONO_CONTROL, 0x02),
        /* The key click on a key press (pmic.md facts 39, 42, 44): every SGOLD2 stock's, over
         * its playback routing (0x0A; the S75's 0x09). */
        ONE_ON(CLICK, D1094XX_AMPLIFIER_GAIN_2, 0x62),
        ONE_ON(CLICK, D1094XX_TONE_CONTROL, 0x67),
        ONE_ON(CLICK, D1094XX_MONO_CONTROL, 0x08),
        ONE_ON(PHONE(EL71) | PHONE(S68), D1094XX_MONO_CONTROL, 0x0A),
        ONE_ON(S75_C81, D1094XX_MONO_CONTROL, 0x09),
        /* EL71 loudspeaker steps 2-16 (dsp-audio-el71.md fact 38). */
        EVERY_ON(PHONE(EL71), D1094XX_AMPLIFIER_GAIN_4_5, 0x88, 0x98, 2),
        RANGE_ON(PHONE(EL71), D1094XX_AMPLIFIER_GAIN_4_5, 0x82, 0x87),
        /* EL71 headset (facts 35, 39, 49): its mono and stereo route and steps 2-16. */
        ONE_ON(PHONE(EL71), D1094XX_SWITCH_MUX_5, 0x0C),
        ONE_ON(PHONE(EL71), D1094XX_STEREO_CONTROL, 0x22),
        ONE_ON(PHONE(EL71), D1094XX_STEREO_CONTROL, 0x01),
        EVERY_ON(PHONE(EL71), D1094XX_AMPLIFIER_GAIN_7_8, 0x91, 0xAD, 2),
        /* The EL71's and E71's switch-off request (pmic.md fact 13); the S75 never writes POWER
           (fact 14). */
        ONE_ON(ELKA_240, D1094XX_POWER, 0x14),
};

/*
 * The S75's stock backlight-on values start VBOOST, which also feeds the flash LED on the W2182
 * (board-s75.md facts 45-47; the C81 has the chip, but no LED fitted): allowed only while the W2182 holds the LED off (D46).
 */
static bool boost_allowed(const struct fw89_board_pmic_stock *stock, uint8_t reg, uint8_t value) {
	bool boost = (reg == D1094XX_LIGHT_ENABLE && value == 0x05) ||
	             (reg == D1094XX_LIGHT_CONTROL && value == stock->light_boost);

	if (fw89_board()->w2182)
		return boost && hal_w2182_boost_safe();
	return boost;
}

/* doc/hw/pmic.md facts 25, 28, 35, 36. */
static bool type_allowed(const struct fw89_board_pmic_stock *stock, uint8_t reg, uint8_t value) {
	for (unsigned int i = 0; i < stock->start_count; i++)
		if (stock->start[i][0] == reg && stock->start[i][1] == value)
			return true;
	switch (reg) {
		case D1094XX_SUPPLY_ENABLE_1:
			return value == stock->supplies_card_off || value == stock->supplies_card_on;
		case D1094XX_SUPPLY_VOLTAGE_3:
			return value == stock->rf_voltage[0] || value == stock->rf_voltage[1];
		case D1094XX_LIGHT_CONTROL:
			return value == stock->light_idle;
		default:
			return false;
	}
}

static bool script_writing;

void hal_pmic_allow_script(bool on) {
	script_writing = on;
}

bool hal_pmic_allowed(uint8_t id, uint8_t reg, uint8_t value) {
	const struct fw89_board_pmic_stock *stock = hal_pmic_stock_for(hal_pmic_type_of(id));

	if (script_writing && reg >= 0x40u && reg <= 0x5Cu)
		return true;
	if (boost_allowed(stock, reg, value) || type_allowed(stock, reg, value))
		return true;
	for (unsigned i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		const struct allow *a = &allowed[i];

		if (a->reg == reg && value >= a->lo && value <= a->hi && (value - a->lo) % a->step == 0 &&
		    (a->phones & (1u << fw89_board()->phone)))
			return true;
	}
	return false;
}
