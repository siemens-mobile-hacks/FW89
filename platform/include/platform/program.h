/* SPDX-License-Identifier: MIT */
/*
 * Console programs as tasks of their own (D111, sdk/guide.md), implemented by the OS port
 * (os/nuttx/boards/pmb887x/src/fw89_program.c).
 *
 * A program's task has its own stack with an inaccessible guard page under it, the given file
 * descriptors as stdin, stdout and stderr, and nothing else of its parent's but the descriptors
 * without O_CLOEXEC. A fault in the task or its threads (data or prefetch abort, undefined
 * instruction, a stack overflow into the guard page) ends that program only: the task continues
 * on a fresh stack in an exit path that writes a line to its stderr and exits with 128 + the
 * signal number. A further fault, in what the exit runs of the program's or in another thread, ends
 * it without that. A stop request (Ctrl-C) ends it the same way, but only where it holds no lock of
 * the core: when its task is found between instructions of its own code (CODE_START..CODE_END),
 * or after a grace time in any case; meanwhile SIGINT interrupts its waits.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PROGRAM_MAX 6
/* SCHED_FIFO, below the services, the UI and the Java VM (java.h): NuttX has no time slicing, so
   a program that never waits must starve nothing else. */
#define PROGRAM_PRIORITY 40

/* The stack a program may ask for, as tools/sdk/fw89pkg.py checks it. */
#define PROGRAM_STACK_MIN 4096
#define PROGRAM_STACK_MAX (1u << 20)

struct program_spawn {
	const char *name;
	int (*entry)(int argc, char **argv);
	char *const *argv; /* argv[0] is the name; NULL-terminated */
	size_t stack;      /* bytes */
	int fd_in, fd_out; /* the program's stdin; stdout and stderr */
	uintptr_t code_start, code_end;
};

/* Starts a program: its pid, or -ENOMEM (no memory for the stack, or no page table for the
 * guard), -EINVAL (a stack outside the limits above), -EAGAIN (PROGRAM_MAX already run), another
 * negative errno from the spawn. */
int program_spawn(const struct program_spawn *spawn);

/* Asks the program to stop (Ctrl-C); program_poll() tells when it has. 0 or -ESRCH. */
int program_stop(int pid);

/* 0 while the program runs or its task still closes its files; 1 once the task is gone, with its
 * exit status (128 + signal after a fault or a stop) in *status and its stack freed: only then may
 * its code go; -ESRCH for no such program. */
int program_poll(int pid, int *status);

/* The pid of the program the calling task or thread belongs to, 0 if none. */
int program_self(void);
