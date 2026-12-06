/* SPDX-License-Identifier: MIT */
#pragma once

/* /dev/keys (pmb887x_input.c). Returns 0 or a negated errno. */
int pmb887x_input_initialize(void);

/* PMIC, battery ADC and the watchdog thread (pmb887x_power.c). Returns 0 or a negated errno. */
int pmb887x_power_initialize(void);
