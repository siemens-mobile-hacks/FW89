/* SPDX-License-Identifier: MIT */
#include "engine.h"
#include "decimal.h"
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENTRY_PRECISION 14

const char *calc_symbol(enum calc_op op) {
	static const char *const labels[] = {"", "+", "−", "×", "÷", "=", "%", "1/x", "±", "AC", "SQRT",
	        "x²", "EXP", "MS", "MR", "M+", "MC"};
	return labels[op];
}

void calc_format(double value, char out[CALC_NUMBER]) {
	decimal(out, value, ENTRY_PRECISION);
}

void calc_reset(struct calc *c) {
	double memory = c->memory;
	bool valid = c->memory_valid;
	*c = (struct calc){.input = "0", .fresh = true, .memory = memory, .memory_valid = valid};
}

static void set_input(struct calc *c, const char *text) {
	strcpy(c->input, text);
	c->fresh = false;
	c->entered = true;
}

/* A number being entered has its exponent without a plus. */
static void drop_plus(char *text) {
	char *exp = strstr(text, "e+");
	if (exp)
		memmove(exp + 1, exp + 2, strlen(exp + 2) + 1);
}

static void begin_input(struct calc *c) {
	if (c->error)
		calc_reset(c);
	if (c->fresh)
		set_input(c, "0");
}

void calc_digit(struct calc *c, unsigned digit) {
	begin_input(c);
	char *exp = strchr(c->input, 'e');
	size_t end = strlen(c->input);
	if (exp) {
		char *digits = exp + 1 + (exp[1] == '-');
		if (strlen(digits) >= 3)
			return;
		if (!strcmp(digits, "0"))
			end--;
	} else {
		size_t digits = end - (c->input[0] == '-') - (strchr(c->input, '.') != NULL);
		if (digits >= ENTRY_PRECISION)
			return;
		if (!strcmp(c->input + (c->input[0] == '-'), "0"))
			end--;
	}
	c->input[end] = '0' + digit;
	c->input[end + 1] = 0;
}

void calc_dot(struct calc *c) {
	begin_input(c);
	if (!strpbrk(c->input, ".e"))
		strcat(c->input, ".");
}

void calc_enter(struct calc *c, double value) {
	char text[CALC_NUMBER];
	if (c->error)
		calc_reset(c);
	calc_format(value, text);
	drop_plus(text);
	c->last_op = CALC_NONE;
	set_input(c, text);
}

void calc_clear_input(struct calc *c) {
	if (c->error)
		calc_reset(c);
	c->last_op = CALC_NONE;
	set_input(c, "0");
}

void calc_delete(struct calc *c) {
	if (c->error || (c->fresh && c->pending && !c->entered)) {
		calc_clear_input(c);
		return;
	}
	if (c->fresh) {
		c->fresh = false;
		c->entered = true;
		c->last_op = CALC_NONE;
		drop_plus(c->input);
	}
	size_t n = strlen(c->input);
	c->input[n - 1] = 0;
	if (!c->input[0] || !strcmp(c->input, "-"))
		set_input(c, "0");
}

static bool number(struct calc *c, double *value) {
	if (c->error)
		return false;
	if (c->fresh) {
		*value = c->value;
		return true;
	}
	errno = 0;
	/* While editing, an incomplete exponent contributes zero. */
	*value = strtod(c->input, NULL);
	if (!isfinite(*value) || (errno == ERANGE && *value == 0)) {
		c->error = CALC_RANGE;
		return false;
	}
	return true;
}

static bool store(struct calc *c, double value) {
	if (!isfinite(value)) {
		c->error = CALC_RANGE;
		return false;
	}
	c->value = value;
	calc_format(value, c->input);
	c->fresh = true;
	c->entered = true;
	return true;
}

static void record(struct calc *c, const char *text) {
	strcpy(c->history[1], c->history[0]);
	snprintf(c->history[0], sizeof(c->history[0]), "%s", text);
}

static bool binary(struct calc *c, enum calc_op op, double left, double right) {
	if (op == CALC_DIV && right == 0) {
		c->error = CALC_DIV_ZERO;
		return false;
	}
	double result = op == CALC_ADD   ? left + right
	                : op == CALC_SUB ? left - right
	                : op == CALC_MUL ? left * right
	                                 : left / right;
	/* An addition or subtraction within one rounding unit of zero has no
	 * significant digits at the calculator's input precision. */
	if ((op == CALC_ADD || op == CALC_SUB) &&
	        fabs(result) <= DBL_EPSILON * fmax(fabs(left), fabs(right)))
		result = 0;
	if (!store(c, result))
		return false;
	char a[CALC_NUMBER], b[CALC_NUMBER], line[CALC_HISTORY];
	calc_format(left, a);
	calc_format(right, b);
	snprintf(line, sizeof(line), "%s %s %s = %s", a, calc_symbol(op), b, c->input);
	record(c, line);
	c->last_op = op;
	c->last_operand = right;
	return true;
}

static void sign(struct calc *c) {
	if (c->fresh && c->entered) {
		store(c, -c->value);
		return;
	}
	if (c->fresh)
		set_input(c, "0");
	char *at = strchr(c->input, 'e');
	at = at ? at + 1 : c->input;
	if (*at == '-')
		memmove(at, at + 1, strlen(at));
	else {
		memmove(at + 1, at, strlen(at) + 1);
		*at = '-';
	}
}

static void exponent(struct calc *c) {
	if (c->fresh) {
		if (!c->entered)
			set_input(c, "1");
		else {
			char *exp = strchr(c->input, 'e');
			if (exp)
				*exp = 0;
			c->fresh = false;
		}
	}
	if (!strchr(c->input, 'e'))
		strcat(c->input, "e");
}

static void unary(struct calc *c, enum calc_op op, double value) {
	double result = value;
	switch (op) {
		case CALC_PERCENT:
			result = value / 100;
			if (c->pending == CALC_ADD || c->pending == CALC_SUB)
				result *= c->accumulator;
			break;
		case CALC_SQRT:
			if (value < 0) {
				c->error = CALC_DOMAIN;
				return;
			}
			result = sqrt(value);
			break;
		case CALC_RECIPROCAL:
			if (value == 0) {
				c->error = CALC_DIV_ZERO;
				return;
			}
			result = 1 / value;
			break;
		case CALC_SQUARE:
			result = value * value;
			break;
		default:
			return;
	}
	if (store(c, result) && (op != CALC_PERCENT || !c->pending)) {
		char a[CALC_NUMBER], line[CALC_HISTORY];
		calc_format(value, a);
		snprintf(line, sizeof(line), "%s(%s) = %s", calc_symbol(op), a, c->input);
		record(c, line);
	}
	c->last_op = CALC_NONE;
}

void calc_apply(struct calc *c, enum calc_op op) {
	switch (op) {
		case CALC_RESET:
			calc_reset(c);
			return;
		case CALC_MC:
			c->memory = 0;
			c->memory_valid = false;
			return;
		case CALC_MR:
			if (c->memory_valid) {
				if (c->error)
					calc_reset(c);
				c->last_op = CALC_NONE;
				store(c, c->memory);
			}
			return;
		default:
			break;
	}
	if (c->error)
		return;
	if (op == CALC_SIGN) {
		sign(c);
		c->last_op = CALC_NONE;
		return;
	}
	if (op == CALC_EXP) {
		exponent(c);
		return;
	}
	double value;
	if (!number(c, &value))
		return;
	if (op == CALC_MS || op == CALC_MPLUS) {
		double saved = op == CALC_MS ? value : c->memory + value;
		if (!isfinite(saved))
			c->error = CALC_RANGE;
		else {
			c->memory = saved;
			c->memory_valid = true;
		}
		return;
	}
	if (op >= CALC_ADD && op <= CALC_DIV) {
		if (c->pending && c->entered) {
			if (!binary(c, c->pending, c->accumulator, value))
				return;
			value = c->value;
		}
		c->accumulator = c->value = value;
		calc_format(value, c->input);
		c->pending = op;
		c->last_op = CALC_NONE;
		c->fresh = true;
		c->entered = false;
	} else if (op == CALC_EQUAL) {
		if (c->pending) {
			if (binary(c, c->pending, c->accumulator, c->entered ? value : c->accumulator))
				c->pending = CALC_NONE;
		} else if (c->fresh && c->last_op)
			binary(c, c->last_op, value, c->last_operand);
		else {
			c->last_op = CALC_NONE;
			store(c, value);
		}
	} else {
		unary(c, op, value);
	}
}
