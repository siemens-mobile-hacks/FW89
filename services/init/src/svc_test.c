/* SPDX-License-Identifier: MIT */
/*
 * fw89 svc-test switch|foreign: the SVC dispatch test (T4.4, test/emu/svc_test.py). The SVC
 * handler is NuttX's own (D17): arm_syscall() takes the command from r0 and ignores the immediate.
 *   switch   two threads hand a semaphore back and forth; every block is NuttX's svc with
 *            SYS_switch_context, so the round trips show its own SVCs work
 *   foreign  a Siemens-style ARM "svc #0x8001" with r0 = 0x1234, which NuttX does not know: the
 *            expected result is "Syscall from 0x<address after the svc>" and a panic in
 *            arm/arm_syscall.c (there is no foreign-SWI handler)
 */
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "debug_cmd.h"

#define ROUND_TRIPS 1000
#define FOREIGN_R0  0x1234

static sem_t ping, pong;
static volatile unsigned pongs;

static void *ponger(void *arg) {
	(void)arg;
	for (unsigned i = 0; i < ROUND_TRIPS; i++) {
		sem_wait(&ping);
		pongs++;
		sem_post(&pong);
	}
	return NULL;
}

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int switch_test(void) {
	pthread_t t;
	unsigned order_errors = 0;
	sem_init(&ping, 0, 0);
	sem_init(&pong, 0, 0);
	pongs = 0;
	if (pthread_create(&t, NULL, ponger, NULL)) {
		printf("svc-test: FAIL no thread\n");
		return -1;
	}
	uint64_t start = now_us();
	for (unsigned i = 0; i < ROUND_TRIPS; i++) {
		sem_post(&ping);
		sem_wait(&pong);
		if (pongs != i + 1)
			order_errors++;
	}
	uint64_t us = now_us() - start;
	pthread_join(t, NULL);
	sem_destroy(&ping);
	sem_destroy(&pong);
	if (pongs != ROUND_TRIPS || order_errors) {
		printf("svc-test: FAIL switch %u of %u round trips, %u out of order\n", pongs, ROUND_TRIPS,
		        order_errors);
		return -1;
	}
	printf("svc-test: switch %u round trips in %llu us (%llu us each) OK\n", ROUND_TRIPS,
	        (unsigned long long)us, (unsigned long long)(us / ROUND_TRIPS));
	return 0;
}

/* ARM state, as Siemens ELFs call the firmware; r0 is the argument. */
__attribute__((target("arm"), naked, noinline)) static void foreign_svc(uint32_t r0) {
	(void)r0;
	__asm__ volatile("svc #0x8001\n\tbx lr\n");
}

int svc_test(int argc, char *argv[]) {
	if (argc == 2 && !strcmp(argv[1], "switch"))
		return switch_test();
	if (argc == 2 && !strcmp(argv[1], "foreign")) {
		uintptr_t at = (uintptr_t)foreign_svc;
		printf("svc-test: foreign svc #0x8001 at 0x%08lx r0=0x%x, return 0x%08lx\n",
		        (unsigned long)at, FOREIGN_R0, (unsigned long)(at + 4));
		fflush(stdout);
		/* The panic writes to the UART directly and would cut off what is still queued. */
		tcdrain(STDOUT_FILENO);
		foreign_svc(FOREIGN_R0);
		printf("svc-test: FAIL foreign svc returned\n");
		return -1;
	}
	printf("svc-test: usage: svc-test switch|foreign\n");
	return -1;
}
