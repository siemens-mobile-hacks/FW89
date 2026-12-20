/* SPDX-License-Identifier: MIT */
#pragma once
#include "engine.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum calc_option {
	MODE,
	MEMORY_STORE,
	MEMORY_RECALL,
	MEMORY_CLEAR,
	COPY,
	EDIT,
	NOTE,
	PERSIST,
	RESET
};

static inline bool calc_preferences(
        const char *text, bool *extended, bool *persist, struct calc *c) {
	if (strlen(text) < 9 || strncmp(text, "1 ", 2) || text[3] != ' ' || text[5] != ' ' ||
	        text[7] != ' ')
		return false;
	unsigned mode = text[2] - '0', keep = text[4] - '0', valid = text[6] - '0';
	char *end;
	double memory = strtod(text + 8, &end);
	if (mode > 1 || keep > 1 || valid > 1 || !isfinite(memory) || end == text + 8 ||
	        (*end && (*end != '\n' || end[1])))
		return false;
	*extended = mode;
	*persist = keep;
	c->memory_valid = keep && valid;
	c->memory = c->memory_valid ? memory : 0;
	return true;
}
