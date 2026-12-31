/* SPDX-License-Identifier: MIT */
/* The library "big" (version VER): PAD bytes that say MARK in their middle, and a variable. With
 * CALLER, a console program that uses it. */
#include <stdio.h>

#include <fw89/package.h>

#ifdef CALLER
FW89_CONSOLE_PROGRAM("caller", "1.0");
FW89_REQUIRES("big", "1.0");
extern int big_mark(void);

int main(void) {
	int first = big_mark();
	printf("mark %d %d\n", first, big_mark());
	return 0;
}
#else
FW89_LIBRARY("big", VER);
FW89_EXPORT(big_mark);

static const char pad[PAD] = {[PAD / 2] = MARK};
static volatile unsigned middle = PAD / 2;
static int calls;

int big_mark(void) {
	return pad[middle] * 100 + calls++;
}
#endif
