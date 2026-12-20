/* SPDX-License-Identifier: MIT */
#pragma once
#include "engine.h"

/* The slot's shell and calculator are built with the same ABI. A request
 * includes the last committed state so it can be retried after a child exit. */
enum calc_action {
	CALC_DIGIT,
	CALC_DOT,
	CALC_DELETE,
	CALC_CLEAR,
	CALC_APPLY
};
struct calc_request {
	struct calc state;
	unsigned action, value;
};

static inline void calc_execute(struct calc_request *request) {
	struct calc *c = &request->state;
	switch (request->action) {
		case CALC_DIGIT:
			calc_digit(c, request->value);
			break;
		case CALC_DOT:
			calc_dot(c);
			break;
		case CALC_DELETE:
			calc_delete(c);
			break;
		case CALC_CLEAR:
			calc_clear_input(c);
			break;
		case CALC_APPLY:
			calc_apply(c, request->value);
			break;
	}
}
