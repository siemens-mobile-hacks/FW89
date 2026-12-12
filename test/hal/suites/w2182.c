/* SPDX-License-Identifier: MIT */
/*
 * hal/w2182: the stock S75 power-up, host-bus pins and MMICIF set-up as the SGOLD2 sees them, the
 * id read, the power-down, and hal_w2182_hold_flash_off() (D46) (doc/hw/w2182.md). With a chip
 * that answers, a read-only probe prints the registers whose stock values are read-modify-writes
 * or belong to the display path (doc/hw/w2182.md facts 18-23); it writes nothing new. The
 * emulator has no W2182 (doc/emu-gaps/2026-12-07-s75-w2182-host-bus.md), so there the id doesn't
 * match and the GPIO set-up and the probe are skipped; on a board without a W2182 nothing may be
 * touched.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/w2182.h>
#include <pmb887x.h>

#include "../tap.h"

#if FW89_IMAGE_HAS_S75
/* An input's DATA bit reads the pin level (hal/gpio.h), so inputs are compared without it. */
#define LEVEL HAL_GPIO_HIGH

static const uint8_t data_pins[] = {78, 79, 80, 81, 82, 83, 84, 85, 24, 30, 23, 91, 92, 93, 94, 95};
static const uint8_t ctrl_pins[] = {25, 26, 96, 97, 98};

/*
 * Registers the stock reads during its set-up (doc/hw/w2182.md fact 24), in its order: their
 * reset values decide the read-modify-writes of facts 12, 20, 21 and 23.
 */
static const uint16_t probe_regs[] = {0x004, 0x040, 0x058, 0x408, 0x40C, 0x410, 0x470, 0x48C, 0x494,
        0x02C, 0x23E8, 0x03C, 0x1C4, 0x1DA4, 0x1DA8, 0x020, 0x908, 0x19C, 0x028, 0x018, 0x024,
        0x41C, 0x420, 0x0C4, 0x098, 0x09C, 0x080, 0x08C, 0x458, 0x0B4, 0x0B8, 0x0D0, 0x0D4, 0x084,
        0x088, 0x094, 0x0A0, 0x7C0};

static void probe(void) {
	unsigned int failed = 0;

	for (unsigned int i = 0; i < sizeof(probe_regs) / sizeof(probe_regs[0]); i++) {
		uint32_t value = 0;
		const int ret = hal_w2182_read(probe_regs[i], &value);
		if (ret < 0)
			failed++;
		tap_diag("reg 0x%03x = 0x%08x%s", probe_regs[i], (unsigned)value,
		        ret < 0 ? " (failed)" : "");
	}
	tap_eq_u32("probe: every register read", 0, failed);
}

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

#if !FW89_IMAGE_HAS_S75
	const uint32_t before = GPIO_PIN(GPIO_CLKOUT2);
	tap_eq_u32("no W2182: power-up", (uint32_t)-ENODEV, (uint32_t)hal_w2182_power_up(&id));
	tap_eq_u32("no W2182: GPIO set-up", (uint32_t)-ENODEV, (uint32_t)hal_w2182_gpio_safe(&lo, &hi));
	tap_eq_u32("no W2182: write", (uint32_t)-ENODEV, (uint32_t)hal_w2182_write(0x41C, 0x02080000));
	hal_w2182_power_down();
	tap_eq_u32("no W2182: CLKOUT2 untouched", before, GPIO_PIN(GPIO_CLKOUT2));
	tap_ok(!hal_w2182_flash_held_off(), "no W2182: flash not reported held off");
	tap_eq_u32("no W2182: hold-off", (uint32_t)-ENODEV, (uint32_t)hal_w2182_hold_flash_off(NULL));
	tap_eq_u32("no W2182: CLKOUT2 still untouched", before, GPIO_PIN(GPIO_CLKOUT2));
#else
	int gpio_ret = -ENODEV;
	const int ret = hal_w2182_power_up(&id);
	tap_diag("power-up %d, id 0x%08x", ret, (unsigned)id);
	tap_eq_u32("DIF_RESET (89) high", 0x0700, GPIO_PIN(GPIO_CLKOUT2));
	tap_eq_u32("MM_EN (112) high", 0x0700, GPIO_PIN(FW89_GPIO_MM_EN));
	tap_eq_u32("DIF_BYPASS (87) low", 0x0500, GPIO_PIN(GPIO_CIF_HSYNC));
	tap_eq_u32("CIF_PD (113) low", 0x0500, GPIO_PIN(GPIO_CIF_PD));
	tap_eq_u32("MM_INT0 (90)", 0x0002, GPIO_PIN(GPIO_CIF_RESET) & ~LEVEL);
	tap_eq_u32("MM_INT1 (63)", 0x0003, GPIO_PIN(GPIO_DSPIN1) & ~LEVEL);
	tap_diag("MM_INT0 (90) level %u, MM_INT1 (63) level %u",
	        hal_gpio_read(GPIO_CIF_RESET) ? 1u : 0u, hal_gpio_read(GPIO_DSPIN1) ? 1u : 0u);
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
		gpio_ret = hal_w2182_gpio_safe(&lo, &hi);
		tap_eq_u32("GPIO set-up", 0, (uint32_t)gpio_ret);
		tap_diag("GPIO 0x41C = 0x%08x, 0x420 = 0x%08x", (unsigned)lo, (unsigned)hi);
		tap_ok(hal_w2182_flash_held_off(), "flash held off");
		probe();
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

	struct hal_w2182_report r;
	const int held = hal_w2182_hold_flash_off(&r);
	tap_diag("hold-off %d: power-up %d, id 0x%08x, GPIO set-up %d, 0x41C = 0x%08x", held,
	        r.power_up, (unsigned)r.id, r.gpio, (unsigned)r.gpio_0_15);
	tap_ok(ret == 0 || held == ret, "hold-off: the power-up's failure");
	tap_ok(ret != 0 || held == gpio_ret, "hold-off: the GPIO set-up's result");
	tap_ok(hal_w2182_flash_held_off() == (held == 0), "hold-off: reported as returned");
	if (held == 0)
		hal_w2182_power_down();
	else
		tap_eq_u32("hold-off failed: powered down (MM_EN low)", 0x0500, GPIO_PIN(FW89_GPIO_MM_EN));
	tap_ok(!hal_w2182_flash_held_off(), "end: flash not reported held off");
#endif
}
