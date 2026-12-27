/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* doc/hw/vibra.md. Clear the drive and verify the stock supply state. */
bool hal_vibra_init(void);
bool hal_vibra_write(uint8_t code);
/* After a crash, with interrupts masked: the PMIC goes on driving the motor by itself. Takes no
   lock. */
void hal_vibra_panic_off(void);
