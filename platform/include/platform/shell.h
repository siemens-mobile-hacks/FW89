/* SPDX-License-Identifier: MIT */
/*
 * NuttX's shell (NSH, apps/nshlib) for the debug console: cat, ls, cp, ps, free, df, mount,
 * hexdump... (doc/debug-console.md, "Debug commands"; D100). One session lives for the whole run, so
 * cd and set carry over from line to line; its commands run on the calling thread and write to
 * the console (stdout, stderr).
 */
#ifndef FW89_PLATFORM_SHELL_H
#define FW89_PLATFORM_SHELL_H

/* Runs one command line (changed in place). 0 when the command succeeded, 1 when it failed, or
   -ENOSYS on an image without NSH. */
int platform_shell_run(char *line);

#endif
