/* SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/wdt.h>

#include "bare.h"
#include "tap.h"

static unsigned int tests, failures;
static const char *suite = "";

void tap_start(const char *name) {
	tests = failures = 0;
	bare_printf("TAP version 13\n# %s\n", name);
}

void tap_suite(const char *name) {
	suite = name;
	bare_printf("# --- %s ---\n", name);
	hal_pmic_wdt_poll();
}

static bool report(bool pass, const char *fmt, va_list ap) {
	tests++;
	if (!pass)
		failures++;
	bare_printf("%s %u - %s: ", pass ? "ok" : "not ok", tests, suite);
	bare_vprintf(fmt, ap);
	bare_printf("\n");
	hal_pmic_wdt_poll();
	return pass;
}

bool tap_ok(bool pass, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	report(pass, fmt, ap);
	va_end(ap);
	return pass;
}

bool tap_eq_u32(const char *name, uint32_t expected, uint32_t actual) {
	if (tap_ok(actual == expected, "%s", name))
		return true;
	tap_diag("expected: %08x", (unsigned)expected);
	tap_diag("actual:   %08x", (unsigned)actual);
	return false;
}

bool tap_in_range(const char *name, uint32_t value, uint32_t min, uint32_t max) {
	if (tap_ok(value >= min && value <= max, "%s", name))
		return true;
	tap_diag("value %u, expected %u..%u", (unsigned)value, (unsigned)min, (unsigned)max);
	return false;
}

void tap_skip(const char *name, const char *reason) {
	tests++;
	bare_printf("ok %u - %s: %s # SKIP %s\n", tests, suite, name, reason);
	hal_pmic_wdt_poll();
}

void tap_diag(const char *fmt, ...) {
	va_list ap;

	bare_printf("# ");
	va_start(ap, fmt);
	bare_vprintf(fmt, ap);
	va_end(ap);
	bare_printf("\n");
	hal_pmic_wdt_poll();
}

unsigned int tap_finish(void) {
	bare_printf("1..%u\n# result: %s (%u failed)\n", tests, failures ? "FAIL" : "PASS", failures);
	return failures;
}
