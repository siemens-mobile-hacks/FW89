/* SPDX-License-Identifier: MIT */
/*
 * NuttX's shell (NSH, apps/nshlib) for the debug console: cat, ls, cp, ps, free, df, mount,
 * hexdump... (doc/debug-console.md, "Debug commands"; D100). One session lives for the whole run, so
 * cd and set carry over from line to line; its commands run on the calling thread and write to
 * the console (stdout, stderr).
 */
#ifndef FW89_PLATFORM_SHELL_H
#define FW89_PLATFORM_SHELL_H

#include <stddef.h>

/* The calling thread's stack and high-water mark, or -ENOSYS without stack colouring. */
int platform_shell_stack(size_t *size, size_t *used, void **base);

/* Runs one command line (changed in place). 0 when the command succeeded, 1 when it failed, or
   -ENOSYS on an image without NSH. */
int platform_shell_run(char *line);

/* An independent NSH parser using the current task's stdio and working directory. */
int platform_shell_local(char *line);
int platform_shell_spawn(int (*entry)(int, char **), const char *name, int fd[3]);

#endif
