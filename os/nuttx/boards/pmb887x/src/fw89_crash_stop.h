/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>

/* Registers the panic notifier that runs before all others (fw89_crash_stop.c). */
void fw89_crash_stop_initialize(void);

/* What the notifier does, once: hal_crash_stop()'s answer, or -1 when it was done or begun before. */
int fw89_crash_stop(void);
/* The phone runs on after it: the next crash stops what was switched on since. */
void fw89_crash_stop_again(void);
void fw89_crash_stop_text(char *text, size_t size, int was);
