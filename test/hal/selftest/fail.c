/* SPDX-License-Identifier: MIT */
/*
 * A deliberately failing assertion between two passing ones: proves that tools/emu/haltest.py
 * fails a run and names the failed test (scripts/check.sh runs it with --expect-fail).
 */
#include <stdbool.h>

#include "../tap.h"

HALTEST_SUITE(fail) {
	tap_ok(true, "a passing assertion before");
	tap_eq_u32("deliberately failing assertion", 1, 2);
	tap_ok(true, "a passing assertion after");
}
