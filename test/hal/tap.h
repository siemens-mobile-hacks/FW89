/* SPDX-License-Identifier: MIT */
/*
 * The bare-metal HAL test framework (doc/development.md, "HAL tests"). Results go to USART0 as
 * TAP version 13 in the bsp unit tests' format, which third_party/bsp/unit/tap-result.awk and
 * tools/emu/haltest.py read:
 *
 *   TAP version 13
 *   # FW89 HAL tests board=<board>
 *   # --- <suite> ---
 *   ok <n> - <suite>: <test>
 *   not ok <n> - <suite>: <test>
 *   ok <n> - <suite>: <test> # SKIP <reason>
 *   # <diagnostic>
 *   1..<n>
 *   # result: PASS (0 failed)          or  # result: FAIL (<k> failed)
 *
 * A suite is a function registered with HALTEST_SUITE in a file of its own; test/hal/main.c runs
 * the suites linked into the image in link order. Every call here serves the PMIC watchdog, so a
 * suite only has to serve it itself while it waits for more than a second without reporting.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct haltest_suite {
	const char *name;
	void (*run)(void);
};

#define HALTEST_KEEP __attribute__((section(".haltest_suites"), used))
#define HALTEST_SUITE(ident)                                                 \
	static void haltest_run_##ident(void);                                   \
	HALTEST_KEEP static const struct haltest_suite haltest_suite_##ident = { \
	        #ident, haltest_run_##ident};                                    \
	static void haltest_run_##ident(void)

/* hal_boot_early()'s flags, as head.S passed them on. */
extern uint32_t haltest_boot_flags;

/* "ok" or "not ok" with the next number; returns pass. */
bool tap_ok(bool pass, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* tap_ok(actual == expected), with both values as diagnostics on failure. */
bool tap_eq_u32(const char *name, uint32_t expected, uint32_t actual);
/* tap_ok(min <= value <= max), with the value and the bounds as diagnostics on failure. */
bool tap_in_range(const char *name, uint32_t value, uint32_t min, uint32_t max);
void tap_skip(const char *name, const char *reason);
/* A "# " line. */
void tap_diag(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* For test/hal/main.c. */
void tap_start(const char *name);
void tap_suite(const char *name);
/* Prints the plan and the result line; returns the number of failures. */
unsigned int tap_finish(void);
