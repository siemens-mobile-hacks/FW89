/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* /dev/keys (pmb887x_input.c). Returns 0 or a negated errno. */
int pmb887x_input_initialize(void);

/* PMIC, charger and battery ADC (pmb887x_power.c). Returns 0 or a negated errno. */
int pmb887x_power_initialize(void);
/* The watchdog thread, last in the board's start: its first check takes the PMIC watchdog over from
 * the tick, and the mounts before it run above its priority, for seconds after a cut. */
void pmb887x_watchdog_start(void);
/* An erase or a write of a mount is done: the board's start gets WATCHDOG_BOOT_LEASE_MS from now.
 * The first format of a whole drive takes longer than that. Nothing after the start. */
void pmb887x_start_goes_on(void);
/* This image's init task is FW89's, which starts the UI. */
bool pmb887x_has_ui(void);
