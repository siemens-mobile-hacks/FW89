/* SPDX-License-Identifier: MIT */
/*
 * RAM-boot images' PMIC write allow-list (doc/ramboot.md, "PMIC allow-list"; D38): hal/i2c refuses
 * any write to the PMIC that the stock firmware doesn't make, with one log line.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The stock firmware writes value to reg on this board. */
bool hal_pmic_allowed(uint8_t reg, uint8_t value);
