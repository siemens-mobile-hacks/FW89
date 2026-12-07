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

/*
 * The list holds for a PMIC with this IDENTIFICATION: the stock firmware's types 2 and 3 (model 5,
 * Dialog 0x85 or ST 0x05, any revision), which take the same code paths (doc/hw/pmic.md
 * facts 16-19). Any other part gets no write at all.
 */
bool hal_pmic_id_allowed(uint8_t id);
