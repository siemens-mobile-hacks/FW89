/* SPDX-License-Identifier: MIT */
#include "engine.h"
#include "decimal.h"
#include <float.h>
#include <assert.h>
#include <string.h>

static void enter(struct calc *c, const char *text) {
	for (; *text; text++) {
		if (*text == '.')
			calc_dot(c);
		else if (*text == 'e')
			calc_apply(c, CALC_EXP);
		else if (*text == '-')
			calc_apply(c, CALC_SIGN);
		else
			calc_digit(c, *text - '0');
	}
}

static void expect(struct calc *c, const char *text) {
	assert(c->error == CALC_OK);
	assert(!strcmp(c->input, text));
}

static void percentage(enum calc_op op, const char *want) {
	struct calc c = {0};
	calc_reset(&c);
	enter(&c, "200");
	calc_apply(&c, op);
	enter(&c, "10");
	calc_apply(&c, CALC_PERCENT);
	calc_apply(&c, CALC_EQUAL);
	expect(&c, want);
}

int main(void) {
	const double values[] = {0, 1.25, -1.75, 0.00001, 0.0001, 99999999999999.8, 1.0 / 3, DBL_MIN,
	        DBL_MAX, DBL_TRUE_MIN};
	for (unsigned i = 0; i < sizeof(values) / sizeof(*values); i++)
		for (int precision = 12; precision <= 17; precision++) {
			char got[32], want[32];
			decimal(got, values[i], precision);
			snprintf(want, sizeof(want), "%.*g", precision, values[i]);
			assert(!strcmp(got, want));
		}

	struct calc c = {0};
	calc_reset(&c);
	enter(&c, "2");
	calc_apply(&c, CALC_ADD);
	enter(&c, "2");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "4");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "6");
	assert(!strcmp(c.history[1], "2 + 2 = 4"));
	assert(!strcmp(c.history[0], "4 + 2 = 6"));

	enter(&c, "0.1");
	calc_apply(&c, CALC_ADD);
	enter(&c, "0.2");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "0.3");
	calc_apply(&c, CALC_SUB);
	enter(&c, "0.3");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "0");
	percentage(CALC_ADD, "220");
	percentage(CALC_SUB, "180");
	percentage(CALC_MUL, "20");
	percentage(CALC_DIV, "2000");

	enter(&c, "2");
	calc_apply(&c, CALC_ADD);
	calc_apply(&c, CALC_MUL);
	enter(&c, "3");
	calc_apply(&c, CALC_ADD);
	expect(&c, "6");
	enter(&c, "4");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "10");
	calc_apply(&c, CALC_DIV);
	enter(&c, "0");
	calc_apply(&c, CALC_EQUAL);
	assert(c.error == CALC_DIV_ZERO);

	enter(&c, "144");
	calc_apply(&c, CALC_SQRT);
	expect(&c, "12");
	calc_apply(&c, CALC_SIGN);
	calc_apply(&c, CALC_SQRT);
	assert(c.error == CALC_DOMAIN);
	enter(&c, "1e999");
	calc_apply(&c, CALC_EQUAL);
	assert(c.error == CALC_RANGE);
	enter(&c, "2e-3");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "0.002");
	calc_apply(&c, CALC_RECIPROCAL);
	expect(&c, "500");
	calc_delete(&c);
	expect(&c, "50");
	calc_apply(&c, CALC_SQUARE);
	expect(&c, "2500");

	enter(&c, "1..23");
	expect(&c, "1.23");
	calc_delete(&c);
	expect(&c, "1.2");
	calc_clear_input(&c);
	enter(&c, "1234567890123456789");
	expect(&c, "12345678901234");

	calc_reset(&c);
	enter(&c, "8");
	calc_apply(&c, CALC_MS);
	expect(&c, "8");
	calc_apply(&c, CALC_ADD);
	enter(&c, "9");
	calc_apply(&c, CALC_MPLUS);
	expect(&c, "9");
	assert(c.memory_valid && c.memory == 17 && c.pending == CALC_ADD);
	calc_clear_input(&c);
	expect(&c, "0");
	calc_apply(&c, CALC_MR);
	expect(&c, "17");
	calc_apply(&c, CALC_EQUAL);
	expect(&c, "25");
	calc_reset(&c);
	assert(c.memory_valid);
	calc_apply(&c, CALC_MC);
	assert(!c.memory_valid);
	expect(&c, "0");
}
