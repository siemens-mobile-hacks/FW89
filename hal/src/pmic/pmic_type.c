/* SPDX-License-Identifier: MIT */
/*
 * The stock firmware's PMIC types and the values it writes per type (doc/hw/pmic.md facts 16,
 * 24-36). No I/O: the RAM-boot allow-list (pmic_allow.c) and the host tests use it as it is.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>

uint8_t hal_pmic_type_of(uint8_t id) {
	switch (id & 0x87u) {
		case 0x84:
			return 0;
		case 0x04:
			return 1;
		case 0x85:
			return 2;
		case 0x05:
			return 3;
		case 0x86:
			return 4;
#ifdef FW89_BOARD_EL71
		case 0x06:
			return 5;
#endif
		default:
			return HAL_PMIC_TYPE_UNKNOWN;
	}
}

#ifdef FW89_BOARD_EL71
/* Facts 25, 28, 33: the start-up shadow per type, and the writes that follow from it. */
static const struct hal_pmic_stock types_0_1 = {
        .supplies_card_off = 0x0D,
        .supplies_card_on = 0x1D,
        .light_idle = 0x01,
        .light_boost = 0x05,
        .rf_voltage = {0x00, 0x08},
        .switch_mux_5_mask = 0x3F,
        .supply_control_set = true,
        .supply_control = 0xB7,
};
static const struct hal_pmic_stock types_2_3 = {
        .supplies_card_off = 0x0D,
        .supplies_card_on = 0x1D,
        .light_idle = 0x3A,
        .light_boost = 0x3E,
        .rf_voltage = {0x12, 0x1A},
        .switch_mux_5_mask = 0xFF,
};
static const struct hal_pmic_stock types_4_5 = {
        .supplies_card_off = 0x0D,
        .supplies_card_on = 0x1D,
        .light_idle = 0xBA,
        .light_boost = 0xBE,
        .rf_voltage = {0x12, 0x1A},
        .switch_mux_5_mask = 0xFF,
};
/* Fact 35: no start-up writes, so the shadow's initial data (fact 27) is what follows. */
static const struct hal_pmic_stock type_unknown = {
        .supplies_card_off = 0x00,
        .supplies_card_on = 0x10,
        .light_idle = 0x00,
        .light_boost = 0x04,
        .rf_voltage = {0x00, 0x08},
        .switch_mux_5_mask = 0xFF,
};

const struct hal_pmic_stock *hal_pmic_stock_for(uint8_t type) {
	switch (type) {
		case 0:
		case 1:
			return &types_0_1;
		case 2:
		case 3:
			return &types_2_3;
		case 4:
		case 5:
			return &types_4_5;
		default:
			return &type_unknown;
	}
}
#else
/* Fact 36: the S75's and S68's start-up image and everything after it are the same for every type. */
static const struct hal_pmic_stock every_type = {
        .supplies_card_off = 0x0D,
        .supplies_card_on = 0x1D,
        .light_idle = 0x3A,
        .light_boost = 0x3E,
        .rf_voltage = {0x12, 0x1A},
        .switch_mux_5_mask = 0xFF,
        .supply_control_set = true,
        .supply_control = 0xFF,
};

const struct hal_pmic_stock *hal_pmic_stock_for(uint8_t type) {
	(void)type;
	return &every_type;
}
#endif
