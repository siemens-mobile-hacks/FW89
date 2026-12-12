// SPDX-License-Identifier: MIT
/* What the board detection found (hal/board.h), for platform/board in the UI runner: nothing on
 * the host. Apart from runner.c, whose SDK headers name the key and role enums too. */
#include <hal/board.h>

const struct hal_board_facts *hal_board_facts(void) {
	static const struct hal_board_facts none;

	return &none;
}
