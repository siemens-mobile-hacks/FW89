/* SPDX-License-Identifier: MIT */
/* An installed program with hot code (D111): "hot N" sums 1..N in a FW89_HOT function, which runs
 * from the hot window, and prints where it ran. */
#include <stdio.h>
#include <stdlib.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("hot", "1.0");

static unsigned calls;

FW89_HOT unsigned hot_sum(unsigned n) {
	unsigned s = 0;
	calls++;
	for (unsigned i = 1; i <= n; i++)
		s += i;
	return s;
}

int main(int argc, char **argv) {
	unsigned n = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 100;
	printf("hot: sum %u calls %u at %p\n", hot_sum(n), calls, (void *)hot_sum);
	return 0;
}
