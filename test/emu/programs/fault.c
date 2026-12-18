/* SPDX-License-Identifier: MIT */
/* "fault null|stack|undef": a program that faults; the terminal and the phone go on (D111). */
#include <stdio.h>
#include <string.h>

#include <fw89/package.h>

FW89_CONSOLE("fault", "1.0");

static volatile int sink;

static volatile int depth = 1 << 30;

static int deep(int n) {
	volatile char pad[256];
	pad[0] = (char)n;
	return n < depth ? deep(n + 1) + pad[0] : 0;
}

int main(int argc, char **argv) {
	const char *how = argc > 1 ? argv[1] : "null";
	printf("fault: %s\n", how);
	fflush(stdout);
	if (!strcmp(how, "null"))
		*(volatile int *)0 = 1;
	else if (!strcmp(how, "stack"))
		sink = deep(0);
	else if (!strcmp(how, "undef"))
		__asm__ volatile(".word 0xe7f000f0");
	else if (!strcmp(how, "code"))
		*(volatile int *)(void *)main = 0;
	printf("fault: survived\n");
	return 0;
}
