/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* doc/hw/vibra.md. Clear the drive and verify the stock supply state. */
bool hal_vibra_init(void);
bool hal_vibra_write(uint8_t code);
