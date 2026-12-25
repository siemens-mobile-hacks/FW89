/* SPDX-License-Identifier: MIT */
/*
 * The time limit of a switch-off or a restart (doc/powerd.md, "Switch-off"). A file system that
 * needs long for a write (a full /data reclaims block after block) can't hold the phone on: when
 * the limit passes, `last` runs whatever the other threads do. power_off() and power_restart() stop
 * the flash writes first, so no erase or program is cut. The watchdog would cut one: until then
 * its clients, any of which may wait for the same file system, get their heartbeats from here.
 */
#pragma once

#include <stdint.h>

#define OFF_LIMIT_MS 12000u

/* One switch-off: started once. Without a thread to be had there is no limit, and the watchdog
 * still ends it. */
void off_limit_start(uint32_t ms, void (*last)(void));
/* Something that may take longer goes on: the whole limit again. */
void off_limit_extend(void);
/* The caller does the last step itself. Doesn't return if the limit has passed. */
void off_limit_last(void);
