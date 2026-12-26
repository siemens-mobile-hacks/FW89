/* SPDX-License-Identifier: MIT */
/*
 * What a crash switches off before anything else, as the stock's crash callbacks do
 * (doc/hw/exit-crashlog.md facts 26-28): the transmitter, the SIM card's contacts, the charge gate.
 * Registers only: from any context, with interrupts off, with none of the drivers started.
 */
#pragma once

/* What was on, as a bit mask. */
#define HAL_CRASH_RADIO  (1u << 0) /* the TPU was running */
#define HAL_CRASH_SIM    (1u << 1) /* the SIM interface was on */
#define HAL_CRASH_CHARGE (1u << 2) /* the charge gate was high */

unsigned int hal_crash_stop(void);
