/* SPDX-License-Identifier: MIT */
/*
 * hal/w2182: the stock S75 power-up, host-bus pins and MMICIF set-up as the SGOLD2 sees them, the
 * id read, and the power-down (doc/hw/w2182.md). The emulator has no W2182
 * (doc/emu-gaps/2026-12-07-s75-w2182-host-bus.md), so there the id doesn't match and the GPIO
 * set-up is skipped; on a board without a W2182 nothing may be touched.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/w2182.h>
#include <pmb887x.h>

#include "../tap.h"

#ifdef FW89_BOARD_S75
/* An input's DATA bit reads the pin level (hal/gpio.h), so inputs are compared without it. */
#define LEVEL HAL_GPIO_HIGH

static const uint8_t data_pins[] = {78, 79, 80, 81, 82, 83, 84, 85, 24, 30, 23, 91, 92, 93, 94, 95};
static const uint8_t ctrl_pins[] = {25, 26, 96, 97, 98};

static bool pins_are(const uint8_t *pins, unsigned int n, uint32_t config, unsigned int skip_pin,
        uint32_t skip_config) {
	for (unsigned int i = 0; i < n; i++) {
		const uint32_t want = pins[i] == skip_pin ? skip_config : config;
		const uint32_t mask = want & HAL_GPIO_OUTPUT ? ~0u : ~LEVEL;
		if ((GPIO_PIN(pins[i]) & mask) != want) {
			tap_diag("pin %u = 0x%04x, expected 0x%04x", pins[i], (unsigned)GPIO_PIN(pins[i]),
			        (unsigned)want);
			return false;
		}
	}
	return true;
}
#endif

HALTEST_SUITE(w2182) {
	uint32_t id = 0, lo = 0, hi = 0;

#ifndef FW89_BOARD_S75
	const uint32_t before = GPIO_PIN(GPIO_CLKOUT2);
	tap_eq_u32("no W2182: power-up", (uint32_t)-ENODEV, (uint32_t)hal_w2182_power_up(&id));
	tap_eq_u32("no W2182: GPIO set-up", (uint32_t)-ENODEV, (uint32_t)hal_w2182_gpio_safe(&lo, &hi));
	tap_eq_u32("no W2182: write", (uint32_t)-ENODEV, (uint32_t)hal_w2182_write(0x41C, 0x02080000));
	hal_w2182_power_down();
	tap_eq_u32("no W2182: CLKOUT2 untouched", before, GPIO_PIN(GPIO_CLKOUT2));
	tap_ok(!hal_w2182_flash_held_off(), "no W2182: flash not reported held off");
#else
	const int ret = hal_w2182_power_up(&id);
	tap_diag("power-up %d, id 0x%08x", ret, (unsigned)id);
	tap_eq_u32("DIF_RESET (89) high", 0x0700, GPIO_PIN(GPIO_CLKOUT2));
	tap_eq_u32("MM_EN (112) high", 0x0700, GPIO_PIN(FW89_GPIO_MM_EN));
	tap_eq_u32("DIF_BYPASS (87) low", 0x0500, GPIO_PIN(GPIO_CIF_HSYNC));
	tap_eq_u32("CIF_PD (113) low", 0x0500, GPIO_PIN(GPIO_CIF_PD));
	tap_eq_u32("MM_INT0 (90)", 0x0002, GPIO_PIN(GPIO_CIF_RESET));
	tap_eq_u32("MM_INT1 (63)", 0x0003, GPIO_PIN(GPIO_DSPIN1));
	tap_ok(pins_are(ctrl_pins, sizeof(ctrl_pins), 0x0030, 0, 0), "bus control pins out ALT2");
	tap_eq_u32("WAITB (86)", 0xA003, GPIO_PIN(GPIO_CIF_PCLK) & ~LEVEL);
	tap_ok(pins_are(data_pins, sizeof(data_pins), 0x0033, 0, 0), "bus data pins ALT2");
	tap_eq_u32("MMICIF CLC", 0x00010100, MMICIF_CLC & 0x00FFFF3D);
	tap_eq_u32("MMICIF CONFIG mode", 1, MMICIF_CONFIG & 3);
	tap_eq_u32("MMICIF +0x48", 0x0400090A, MMICIF_TRANSFER_CONFIG);
	tap_eq_u32("MMICIF +0x50", 0x1F1F1F00, MMICIF_UNK50);
	tap_eq_u32("MMICIF +0x54", 0x09000200, MMICIF_UNK54);

	if (ret == 0) {
		tap_eq_u32("id", HAL_W2182_CHIP_ID, id);
		tap_eq_u32("MMICIF +0x44 after the id", 0x158, MMICIF_UNK44 & 0x3D8);
		tap_eq_u32("GPIO set-up", 0, (uint32_t)hal_w2182_gpio_safe(&lo, &hi));
		tap_diag("GPIO 0x41C = 0x%08x, 0x420 = 0x%08x", (unsigned)lo, (unsigned)hi);
		tap_ok(hal_w2182_flash_held_off(), "flash held off");
	} else {
		tap_ok(ret == -ENODEV || ret == -ETIMEDOUT, "no chip: -ENODEV or -ETIMEDOUT");
		tap_eq_u32("MMICIF +0x44 without a chip", 0x140, MMICIF_UNK44 & 0x3D8);
		tap_eq_u32("no chip: GPIO set-up refused", (uint32_t)-ENODEV,
		        (uint32_t)hal_w2182_gpio_safe(&lo, &hi));
		tap_eq_u32("no chip: write refused", (uint32_t)-ENODEV,
		        (uint32_t)hal_w2182_write(0x41C, 0x02080000));
		tap_ok(!hal_w2182_flash_held_off(), "no chip: flash not reported held off");
		tap_skip("GPIO set-up read-back", "the emulator has no W2182");
	}

	hal_w2182_power_down();
	tap_eq_u32("off: MM_EN low", 0x0500, GPIO_PIN(FW89_GPIO_MM_EN));
	tap_eq_u32("off: DIF_RESET low", 0x0500, GPIO_PIN(GPIO_CLKOUT2));
	tap_eq_u32("off: DIF_BYPASS high", 0x0700, GPIO_PIN(GPIO_CIF_HSYNC));
	tap_ok(pins_are(data_pins, sizeof(data_pins), 0xC100, GPIO_DIF_D0, 0xA100), "off: bus idle");
	tap_ok(!hal_w2182_flash_held_off(), "off: flash not reported held off");
#endif
}
