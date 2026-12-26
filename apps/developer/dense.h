/* SPDX-License-Identifier: MIT */
/* A crash's text (fw89_exit_log_read) for a small screen. No SDK: test/host/apps/test_dense.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * Writes text to out (at most size bytes with the NUL) in fewer and shorter lines:
 *   - no empty lines;
 *   - a stamp "YYYY-MM-DD HH:MM:SS up=S.mmm " is only the seconds up, "S.mmm ", but the first one
 *     and one after the clock was set; in NuttX's dump, whose lines all have one time, it goes,
 * with the name of the function that wrote the line;
 *   - registers "r0 ..." four a line if wide, else two, also NuttX's; a line that was there already
 *     is left out;
 *   - NuttX's stack in the same way: "stack ADDRESS", again every 4 KiB, then lines that start with
 *     the address's last three digits; "*" stands for lines equal to the one above, as in hexdump.
 */
void dense(const char *text, char *out, size_t size, bool wide);
