/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* Registers /dev/data and mounts sieffs on /data (and, in a RAM-boot image, /cache and /config):
 * fw89_data.c. */
int fw89_data_mount(void);
/* Holds /data's flash lock (on true) or lets it go: while held, sieffs neither reads, programs nor
 * erases, so a thread may erase another block of the same read-while-write partition (EXIT). */
void fw89_data_hold(bool on);
