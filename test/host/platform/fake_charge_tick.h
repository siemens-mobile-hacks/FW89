/* SPDX-License-Identifier: MIT */
/* A host model of hal/charge_tick.h: the test advances the tick by hand. */
#pragma once

#include <stdbool.h>

/* Runs n tick interrupts: the sampled slots and the pulse edges, as the HAL's interrupt does. */
void fake_charge_tick(unsigned int n);
bool fake_charge_tick_running(void);
