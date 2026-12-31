/* SPDX-License-Identifier: MIT */
/* A console program NAME with PAD bytes of read-only data, to fill the area. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM(NAME, "1.0");

static const char pad[PAD] = {NAME[0]};
static int runs = 3;
static volatile unsigned first, last = PAD - 1;

int main(void) {
	printf("%s %c %d %u\n", NAME, pad[first], runs++, (unsigned)pad[last]);
	return 0;
}
