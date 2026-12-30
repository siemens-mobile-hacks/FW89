/* SPDX-License-Identifier: MIT */
/* What a switch-off and a restart do first, on every phone. */
#pragma once

/* No erase or program is cut by the power going: a cut erase leaves a half-erased block
 * (doc/hw/nor-flash.md). Waits at most 5 s, so the watchdog is still served meanwhile. */
void power_stop_flash_writes(void);

/* Before the first step that can wait for a lock. First the lines the console still holds, at most 178 ms
 * of them at its rate: they are what a tester sends. A lock's holder may never run again (no priority
 * inheritance), so from here on nothing serves the PMIC's watchdog: if a step hangs, it switches the
 * phone off, 3 s after the last toggle (WDT_TIME, doc/hw/watchdog.md facts 11, 21). The steps
 * together have to stay below the 2.2 s the stocks leave between two toggles. */
void power_last_steps(void);

/* Freeze writes and stop the SIM and charger before the chip-specific reset sequence. */
void power_prepare_restart(void);
