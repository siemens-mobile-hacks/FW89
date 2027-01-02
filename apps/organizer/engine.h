/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>

#define CALC_NUMBER  32
#define CALC_HISTORY 112

enum calc_op {
	CALC_NONE,
	CALC_ADD,
	CALC_SUB,
	CALC_MUL,
	CALC_DIV,
	CALC_EQUAL,
	CALC_PERCENT,
	CALC_RECIPROCAL,
	CALC_SIGN,
	CALC_RESET,
	CALC_SQRT,
	CALC_SQUARE,
	CALC_EXP,
	CALC_MS,
	CALC_MR,
	CALC_MPLUS,
	CALC_MC
};

enum calc_error {
	CALC_OK,
	CALC_DIV_ZERO,
	CALC_DOMAIN,
	CALC_RANGE
};

struct calc {
	char input[CALC_NUMBER], history[2][CALC_HISTORY];
	double value, accumulator, last_operand, memory;
	enum calc_op pending, last_op;
	enum calc_error error;
	bool memory_valid, fresh, entered;
};

const char *calc_symbol(enum calc_op op);
void calc_format(double value, char out[CALC_NUMBER]);
void calc_reset(struct calc *c);
void calc_digit(struct calc *c, unsigned digit);
void calc_dot(struct calc *c);
/* The number becomes the one being entered. */
void calc_enter(struct calc *c, double value);
void calc_delete(struct calc *c);
void calc_clear_input(struct calc *c);
void calc_apply(struct calc *c, enum calc_op op);
