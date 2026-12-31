/* SPDX-License-Identifier: MIT */
/* Hot code (in the hot window) calling the core, with a variable of its own. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("hotprog", "1.0");

extern int core_add(int a, int b);

static int calls;

FW89_HOT int hot_twice(int x) {
	calls++;
	return core_add(x, x);
}

int main(int argc, char **argv) {
	(void)argv;
	int r = hot_twice(argc * 10);
	r += hot_twice(1);
	printf("hot %d calls %d\n", r, calls);
	return 0;
}
