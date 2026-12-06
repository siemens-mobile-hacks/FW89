/* SPDX-License-Identifier: MIT */
/*
 * Debug-build commands on the serial console: one line per command, "fw89 <name> [args]" (the
 * "fw89 " prefix is optional). Each command prints its results as "<name>: ..." lines.
 */
#pragma once

/* Reads and runs commands from stdin; returns only at end of input. */
void debug_cmd_loop(void);

/* The commands. */
int display_test(int argc, char *argv[]);
int key_log(int argc, char *argv[]);
int fs_cmd(int argc, char *argv[]);
int rww_cmd(int argc, char *argv[]);
