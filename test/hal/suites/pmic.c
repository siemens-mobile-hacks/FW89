/* SPDX-License-Identifier: MIT */
/*
 * hal/pmic: identification, locked read-modify-write and sequences (on LIGHT_PWM2, restored
 * afterwards), the turn-off reason and the IRQ status reads. The power-off request is tested in
 * the emulator test (test/emu/power_test.py), not here.
 */
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <peripheral/pmic/D1094XX.h>

#include "../tap.h"

HALTEST_SUITE(pmic) {
	uint8_t saved = 0, v = 0, reason = 0xEE, irq[2] = {0xEE, 0xEE};

	tap_eq_u32("hal_pmic_init", 0, (uint32_t)hal_pmic_init());
	tap_eq_u32("hal_pmic_init again", 0, (uint32_t)hal_pmic_init());
	uint8_t id = hal_pmic_id();
	tap_diag("PMIC identification 0x%02x", id);
	tap_eq_u32("a Dialog D1094 (vendor bit, model 4..6)", 1,
	        (id & D1094XX_IDENTIFICATION_VENDOR) != 0 && (id & 7) >= 4 && (id & 7) <= 6);

	tap_eq_u32("read LIGHT_PWM2", 0, (uint32_t)hal_pmic_read(D1094XX_LIGHT_PWM2, &saved));
	tap_eq_u32("write LIGHT_PWM2", 0, (uint32_t)hal_pmic_write(D1094XX_LIGHT_PWM2, 0xA5));
	tap_eq_u32("update bits 0..3", 0, (uint32_t)hal_pmic_update(D1094XX_LIGHT_PWM2, 0x0F, 0x3C));
	hal_pmic_read(D1094XX_LIGHT_PWM2, &v);
	tap_eq_u32("only the masked bits changed", 0xAC, v);
	static const uint8_t seq[][2] = {{D1094XX_LIGHT_PWM2, 0x11}, {D1094XX_LIGHT_PWM2, 0x22}};
	tap_eq_u32("sequence", 0, (uint32_t)hal_pmic_write_seq(seq, 2));
	hal_pmic_read(D1094XX_LIGHT_PWM2, &v);
	tap_eq_u32("the sequence's last value", 0x22, v);
	hal_pmic_write(D1094XX_LIGHT_PWM2, saved);
	hal_pmic_read(D1094XX_LIGHT_PWM2, &v);
	tap_eq_u32("LIGHT_PWM2 restored", saved, v);

	tap_eq_u32("TURNOFF_REASON read", 0, (uint32_t)hal_pmic_turnoff_reason(&reason));
	tap_diag("TURNOFF_REASON 0x%02x", reason);
	tap_eq_u32("IRQ_STATUS read", 0, (uint32_t)hal_pmic_irq_status(irq));
	tap_diag("IRQ_STATUS 0x%02x 0x%02x", irq[0], irq[1]);
}
