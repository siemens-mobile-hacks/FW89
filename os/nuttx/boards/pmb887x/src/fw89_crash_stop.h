/* SPDX-License-Identifier: MIT */
#pragma once

/* Registers the panic notifier that runs before all others (fw89_crash_stop.c). */
void fw89_crash_stop_initialize(void);
