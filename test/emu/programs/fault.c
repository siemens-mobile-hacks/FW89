/* SPDX-License-Identifier: MIT */
/* "fault null|stack|undef|code|paged|paged-write|threads": a program that faults; the terminal and
 * the phone go on (D111). */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("fault", "1.0");

/* A RAM boot's paged section (doc/paging.md), which doesn't fill its 8 MiB; no memory otherwise. */
#define PAGED 0xA9000000

static volatile int sink;

static volatile int depth = 1 << 30;

static int deep(int n) {
	volatile char pad[256];
	pad[0] = (char)n;
	return n < depth ? deep(n + 1) + pad[0] : 0;
}

static volatile int faulting;

/* Keeps the terminal's pipe full, so that the first fault's exit waits to write its line, and
 * faults itself meanwhile. */
static void *second(void *arg) {
	static const char line[] = "busy busy busy busy busy busy\n";
	while (!faulting)
		write(1, line, sizeof(line) - 1);
	*(volatile int *)0 = 1;
	return arg;
}

static void threads(void) {
	pthread_attr_t attr;
	struct sched_param param;
	pthread_t thread;
	int policy;
	pthread_getschedparam(pthread_self(), &policy, &param);
	param.sched_priority++;
	pthread_attr_init(&attr);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedparam(&attr, &param);
	if (pthread_create(&thread, &attr, second, NULL))
		return;
	usleep(200000);
	faulting = 1;
	*(volatile int *)0 = 1;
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
	else if (!strcmp(how, "threads"))
		threads();
	else if (!strcmp(how, "code"))
		*(volatile int *)(void *)main = 0;
	else if (!strcmp(how, "paged"))
		sink = *(volatile int *)(PAGED + 0x7FF000);
	else if (!strcmp(how, "paged-write"))
		*(volatile int *)PAGED = 0;
	printf("fault: survived\n");
	return 0;
}
