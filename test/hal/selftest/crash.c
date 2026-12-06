/* SPDX-License-Identifier: MIT */
/*
 * An undefined instruction after one passing assertion: proves that an exception ends the run with
 * os/bare's PANIC line and that tools/emu/haltest.py reports the suite it happened in.
 */
#include <stdbool.h>

#include "../tap.h"

HALTEST_SUITE(crash) {
	tap_ok(true, "a passing assertion before the crash");
	__asm__ volatile(".word 0xe7f000f0"); /* permanently undefined in ARM state */
	tap_ok(false, "not reached");
}
