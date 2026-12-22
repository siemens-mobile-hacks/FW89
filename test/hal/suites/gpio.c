/* SPDX-License-Identifier: MIT */
/*
 * hal/gpio: pin configuration, levels and the SCU's external interrupts (doc/hw/keypad.md facts
 * 11-15). The interrupt is raised by driving MMCI_DAT1 (GPIO 39) in manual mode with its input
 * function on EXTI1: the pin's own input path sees the level it drives (the bsp's
 * unit/keypad/scan.c shows the same for the keypad inputs). GPIO 39 only reaches a test point
 * on the S75 (board-s75.md fact 9); on the EL71 it is OPEN_CLOSE_SW2, which the slider's sensor
 * drives (board-el71.md fact 12), so nothing is driven there. The suite restores the pin and the EXTI edges as it found them.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/gpio.h>
#include <hal/stm.h>

#include "../tap.h"

#define PIN  GPIO_MMCI_DAT1
#define LINE 1
#define DRIVE(lvl) \
	(HAL_GPIO_IN_ALT(2) | HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | ((lvl) ? HAL_GPIO_HIGH : 0))
#define WAIT_US 20000u

static volatile uint32_t calls;
static volatile unsigned int last_line;
static void *volatile last_arg;

static void handler(unsigned int line, void *arg) {
	calls++;
	last_line = line;
	last_arg = arg;
}

static bool wait_calls(uint32_t n) {
	uint32_t start = hal_stm_us();

	while (calls < n && hal_stm_us() - start < WAIT_US)
		;
	return calls >= n;
}

static void quiet(void) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start < WAIT_US)
		;
}

static void drive(bool high) {
	hal_gpio_config(PIN, DRIVE(high));
}

HALTEST_SUITE(gpio) {
	uint32_t saved = hal_gpio_get_config(PIN);
	uint32_t saved_edge = SCU_EXTI_EDGE;
	unsigned int alt = 99;

	hal_gpio_config(PIN, HAL_GPIO_MANUAL | HAL_GPIO_PULLUP | HAL_GPIO_ENAQ);
	tap_eq_u32("config reads back", HAL_GPIO_MANUAL | HAL_GPIO_PULLUP | HAL_GPIO_ENAQ,
	        hal_gpio_get_config(PIN) & ~HAL_GPIO_HIGH);
	tap_eq_u32("register holds the config", GPIO_PS_MANUAL | GPIO_PDPU_PULLUP | GPIO_ENAQ_ON,
	        GPIO_PIN(PIN) & ~GPIO_DATA);

	tap_eq_u32("GPIO 39 feeds EXTI1", 1, (uint32_t)hal_gpio_exti_line(PIN, &alt));
	tap_eq_u32("through ALT2", 2, alt);
	tap_eq_u32("DIF_HD feeds EXTI7", 7, (uint32_t)hal_gpio_exti_line(GPIO_DIF_HD, NULL));
	tap_eq_u32("KP_IN0 feeds EXTI0", 0, (uint32_t)hal_gpio_exti_line(GPIO_KP_IN0, NULL));
	tap_ok(hal_gpio_exti_line(GPIO_KP_IN1, NULL) < 0, "a pin without an EXTI function has none");
	tap_ok(hal_exti_attach(HAL_EXTI_LINES, HAL_EXTI_BOTH, 2, handler, 0) < 0,
	        "attach refuses a line that doesn't exist");

	if (fw89_board_is(FW89_PHONE_EL71)) {
		hal_gpio_config(PIN, saved);
		tap_skip("driven levels and edges", "the slider's sensor drives the pin");
		return;
	}
	hal_gpio_config(PIN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	hal_gpio_write(PIN, true);
	tap_ok(hal_gpio_read(PIN), "a manual output driven high reads high");
	hal_gpio_write(PIN, false);
	tap_ok(!hal_gpio_read(PIN), "a manual output driven low reads low");
	tap_eq_u32("write changes only the level", GPIO_PS_MANUAL | GPIO_DIR_OUT, GPIO_PIN(PIN));

	drive(true);
	quiet();
	calls = 0;
	tap_ok(hal_exti_attach(LINE, HAL_EXTI_BOTH, 2, handler, (void *)&calls) == 0, "attach EXTI1");
	tap_eq_u32("EXTI1 edge is both", SCU_EXTI_EDGE_EXT1_ANY, SCU_EXTI_EDGE & SCU_EXTI_EDGE_EXT1);
	tap_eq_u32("other lines' edges are kept", saved_edge & ~SCU_EXTI_EDGE_EXT1,
	        SCU_EXTI_EDGE & ~SCU_EXTI_EDGE_EXT1);
	tap_eq_u32("the line starts disabled", 0, SCU_EXTI1_SRC & MOD_SRC_SRE);
	drive(false);
	quiet();
	tap_eq_u32("no call while disabled", 0, calls);

	hal_exti_enable(LINE);
	quiet();
	tap_eq_u32("enable drops the request raised while disabled", 0, calls);
	drive(true);
	tap_ok(wait_calls(1), "a rising edge calls the handler");
	tap_eq_u32("with its line", LINE, last_line);
	tap_ok(last_arg == (void *)&calls, "and its argument");
	tap_eq_u32("the request is cleared", 0, SCU_EXTI1_SRC & MOD_SRC_SRR);
	drive(false);
	tap_ok(wait_calls(2), "a falling edge calls the handler");
	quiet();
	tap_eq_u32("one call per edge", 2, calls);

	hal_exti_detach(LINE);
	hal_exti_attach(LINE, HAL_EXTI_RISING, 2, handler, NULL);
	hal_exti_enable(LINE);
	calls = 0;
	drive(true);
	tap_ok(wait_calls(1), "rising only: the rising edge calls");
	drive(false);
	quiet();
	tap_eq_u32("rising only: the falling edge doesn't", 1, calls);

	hal_exti_disable(LINE);
	drive(true);
	quiet();
	tap_eq_u32("disable stops the calls", 1, calls);

	hal_exti_detach(LINE);
	tap_eq_u32("detach turns the edge off", 0, SCU_EXTI_EDGE & SCU_EXTI_EDGE_EXT1);
	SCU_EXTI_EDGE = saved_edge;
	hal_gpio_config(PIN, saved);
}
