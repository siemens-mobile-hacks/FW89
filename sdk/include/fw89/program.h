/* SPDX-License-Identifier: MIT */
/*
 * Programs and apps from .elf files (D111, sdk/guide.md): Files and the terminal run them from
 * RAM, linked at load. A console program runs as a task of its own; a UI app runs on the UI
 * thread like a built-in one while it is open.
 */
#pragma once

#include <stddef.h>

#define FW89_MODULE_CONSOLE 1
#define FW89_MODULE_UI      2
#define FW89_MODULE_LIBRARY 3

/* What the file at PATH is: FW89_MODULE_*, or a negative errno (-ENOEXEC for no FW89 module). */
int fw89_module_kind(const char *path);

/* Runs the console program at PATH with ARGC arguments (argv[0] is its name). *IN gets the write
 * end of its stdin, *OUT the read end of its stdout and stderr, both non-blocking, for the caller
 * to close once the program ended. Its pid, or a negative errno with a line for the user in WHY
 * (-ENOMEM: not enough memory; -ENOEXEC: not a console program; -ENOENT: a missing import or
 * provider; -EPROTO: built for another firmware). */
int fw89_program_start(const char *path, int argc, char *const argv[], int *in, int *out,
        char *why, size_t len);

/* 0 while the program runs, 1 once it has ended (*status: its exit status, 128 + a signal number
 * after a crash or Ctrl-C), or a negative errno. Its memory is freed by the call that returns 1. */
int fw89_program_poll(int pid, int *status);

/* Ctrl-C: the program ends as soon as that is safe. 0 or -ESRCH. */
int fw89_program_stop(int pid);

/* Starts the UI app at PATH, passing ARG (or NULL) to its open callback; it is listed with the
 * running apps until it closes. In place of the phone's own app of that name, which must be closed
 * (-EBUSY) and is back once this one closes. 0 or a negative errno with a line for the user in
 * WHY. */
int fw89_app_start_file(const char *path, const char *arg, char *why, size_t len);

/* Synchronize instruction and data caches after writing native code (SDK
 * 0.103). Pass the modified byte range before executing or publishing it.
 * The caller owns the storage and must synchronize access between threads. */
void fw89_code_sync(const void *address, size_t bytes);
