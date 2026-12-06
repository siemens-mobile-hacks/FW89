/* SPDX-License-Identifier: MIT */
/*
 * The HAL test program: os/bare's entry for an image built by os/bare/build.sh's haltest mode.
 * Runs every suite linked in (test/hal/tap.h), prints the TAP result and then only serves the
 * PMIC watchdog, so tools/emu/haltest.py can read the result at leisure.
 */
#include <stdint.h>

#include <board.h>
#include <hal/usart.h>
#include <hal/wdt.h>

#include "bare.h"
#include "tap.h"

#define BAUD 115200

/* Linker symbols (os/bare/fw89-bare.ld). */
extern const struct haltest_suite _shaltest_suites[], _ehaltest_suites[];

uint32_t haltest_boot_flags;

_Noreturn void fw89_os_start(uint32_t boot_flags) {
	hal_usart0_init(BAUD);
	bare_init_ram();
	haltest_boot_flags = boot_flags;
	bare_os_init();

	tap_start("FW89 HAL tests board=" FW89_BOARD_ID);
	for (const struct haltest_suite *s = _shaltest_suites; s < _ehaltest_suites; s++) {
		uint32_t unhandled = bare_irq_unhandled();

		tap_suite(s->name);
		s->run();
		if (bare_irq_unhandled() != unhandled)
			tap_ok(false, "every interrupt had a handler (%u without)",
			        (unsigned)(bare_irq_unhandled() - unhandled));
	}
	tap_finish();
	for (;;)
		hal_pmic_wdt_poll();
}
