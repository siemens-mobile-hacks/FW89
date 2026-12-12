/* SPDX-License-Identifier: MIT */
/*
 * The S75's W2182 audio bring-up helpers and the PMIC audio registers for dsp-info. The routing
 * itself is the stock script's (platform/dsp/routing.c, D85).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/w2182.h>
#include <platform/audio_route.h>

int audio_route_chip_step(unsigned int step, const char **desc, bool *held_off) {
	static const char *const names[AUDIO_CHIP_STEPS] = {
	        "pin bypass off (chip on the host bus, CLK32 on)",
	        "+ 0x028 = 0x32002083 (fact 20, has mode 0xC002's 0x28 bits)",
	        "+ mode 0xC002: 0x810 |= 0x4000",
	        "+ 0x830 |= 0x00010001",
	        "+ 0x018, 0x024, index 5 (fact 20)",
	        "pin bypass on again",
	};
	int ret = -ENODEV;

	*desc = step >= 1 && step <= AUDIO_CHIP_STEPS ? names[step - 1] : "?";
	*held_off = false;
	if (fw89_board_is(FW89_PHONE_S75)) {
		static const enum hal_w2182_stage fact20[] = {
		        HAL_W2182_STAGE_CLK18, HAL_W2182_STAGE_CLK24, HAL_W2182_STAGE_IDX5};

		switch (step) {
			case 1:
				ret = hal_w2182_bypass(false);
				break;
			case 2:
				ret = hal_w2182_stage(HAL_W2182_STAGE_CLK28);
				break;
			case 3:
				ret = hal_w2182_stage(HAL_W2182_STAGE_C002);
				break;
			case 4:
				ret = hal_w2182_stage(HAL_W2182_STAGE_830);
				break;
			case 5:
				ret = 0;
				for (unsigned int i = 0; i < sizeof(fact20) / sizeof(fact20[0]) && ret == 0; i++)
					ret = hal_w2182_stage(fact20[i]);
				break;
			case 6:
				ret = hal_w2182_bypass(true);
				break;
			default:
				ret = -EINVAL;
		}
		*held_off = hal_w2182_flash_held_off();
	} else {
		(void)step;
	}
	return ret;
}

int audio_route_chip_route(bool *held_off) {
	int ret = -ENODEV;

	*held_off = false;
	if (fw89_board_is(FW89_PHONE_S75)) {
		const bool was_bypassed = hal_w2182_bypassed();

		ret = was_bypassed ? hal_w2182_bypass(false) : 0;
		if (ret == 0)
			ret = hal_w2182_stage(HAL_W2182_STAGE_ROUTE);
		if (was_bypassed && hal_w2182_flash_held_off()) {
			const int back = hal_w2182_bypass(true);

			if (ret == 0)
				ret = back;
		}
		*held_off = hal_w2182_flash_held_off();
	}
	return ret;
}

int audio_route_chip_regs(const uint16_t **regs, const uint32_t **stock, uint32_t *stock_id,
        uint32_t *now, size_t n, size_t *count, int *now_ret) {
	if (fw89_board_is(FW89_PHONE_S75)) {
		const int ret = hal_w2182_snapshot(regs, stock, count, stock_id);

		*now_ret = hal_w2182_dump(now, n < *count ? n : *count);
		return ret;
	} else {
		(void)now;
		(void)n;
		*regs = NULL;
		*stock = NULL;
		*stock_id = 0;
		*count = 0;
		*now_ret = -ENODEV;
		return -ENODEV;
	}
}

int audio_route_chip_pins(struct audio_route_chip_pins *p) {
	struct hal_w2182_pins h;
	const int ret = hal_w2182_pins(&h);

	*p = (struct audio_route_chip_pins){
	        .powered = h.powered,
	        .bypassed = h.bypassed,
	        .clk32 = h.clk32,
	        .con2 = h.con2,
	        .clk32_pin = h.clk32_pin,
	        .dif_bypass = h.dif_bypass,
	        .reset = h.reset,
	        .mm_en = h.mm_en,
	};
	for (size_t i = 0; i < sizeof(p->i2s) / sizeof(p->i2s[0]); i++)
		p->i2s[i] = h.i2s[i];
	return ret;
}

int audio_route_pmic_regs(uint8_t values[AUDIO_PMIC_COUNT]) {
	int ret = 0;

	for (unsigned int i = 0; i < AUDIO_PMIC_COUNT; i++) {
		const int r = hal_pmic_read((uint8_t)(AUDIO_PMIC_FIRST + i), &values[i]);

		if (r < 0) {
			values[i] = 0;
			if (ret == 0)
				ret = r;
		}
	}
	return ret;
}
