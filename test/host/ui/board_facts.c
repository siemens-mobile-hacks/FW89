// SPDX-License-Identifier: MIT
/* What the board detection found (hal/board.h), for platform/board in the UI runner: nothing on
 * the host. Apart from runner.c, whose SDK headers name the key and role enums too. */
#include <stdlib.h>

#include <hal/board.h>
#include <platform/board.h>

const struct hal_board_facts *hal_board_facts(void) {
	static const struct hal_board_facts none;

	return &none;
}

void __real_platform_board_device(struct platform_board_device *out);
void __wrap_platform_board_device(struct platform_board_device *out);

/* FW89_TEST_SQUARE: a C65, as no phone with a 130 x 130 screen has a card slot. FW89_TEST_SLIDER:
 * with a slider, as the SL65. */
void __wrap_platform_board_device(struct platform_board_device *out) {
	__real_platform_board_device(out);
	if (getenv("FW89_TEST_SQUARE")) {
		out->model = "C65";
		out->has_card = false;
	}
	if (getenv("FW89_TEST_SLIDER"))
		out->slider = true;
}
