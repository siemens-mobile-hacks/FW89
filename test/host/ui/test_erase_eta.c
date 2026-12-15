/* SPDX-License-Identifier: MIT */
/* ui/port/erase_eta.c: Erase drives' time left from the average block time. */
#include <stdio.h>

#include "erase_eta.h"

static int failures;

#define CHECK(cond)                                                \
	do {                                                           \
		if (!(cond)) {                                             \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			failures++;                                            \
		}                                                          \
	} while (0)

int main(void) {
	struct erase_eta e = {0};
	/* The first look only starts the clock: blocks done before it aren't timed. */
	CHECK(erase_eta_left_s(&e, 5, 157, 10000) == -1);
	CHECK(erase_eta_left_s(&e, 6, 157, 11000) == -1);
	CHECK(erase_eta_left_s(&e, 7, 157, 12000) == -1);
	/* 3 blocks in 3 s: 1 s each, 149 left. */
	CHECK(erase_eta_left_s(&e, 8, 157, 13000) == 149);
	/* 4.1 s for 4 blocks, 148 left: 151.7 s, rounded up. */
	CHECK(erase_eta_left_s(&e, 9, 157, 14100) == 152);
	/* Slower blocks raise it: 10 blocks in 40 s, 142 left. */
	CHECK(erase_eta_left_s(&e, 15, 157, 50000) == 568);
	/* The last block, and 0 at the end. */
	CHECK(erase_eta_left_s(&e, 156, 157, 10000 + 151 * 1000) == 1);
	CHECK(erase_eta_left_s(&e, 157, 157, 200000) == 0);
	/* A new erase (done back below where it began) starts over. */
	CHECK(erase_eta_left_s(&e, 0, 100, 300000) == -1);
	CHECK(erase_eta_left_s(&e, 3, 100, 303000) == 97);
	/* The clock wrapping between looks still gives the elapsed time. */
	e = (struct erase_eta){0};
	CHECK(erase_eta_left_s(&e, 0, 10, 0xFFFFF000u) == -1);
	CHECK(erase_eta_left_s(&e, 4, 10, 0xFFFFF000u + 4000) == 6);
	/* done past total never gives a time. */
	CHECK(erase_eta_left_s(&e, 11, 10, 0xFFFFF000u + 9000) == -1);
	if (!failures)
		printf("test_erase_eta: OK\n");
	return failures ? 1 : 0;
}
