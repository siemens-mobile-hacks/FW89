/* SPDX-License-Identifier: MIT */
/*
 * RAM-boot images' PMIC write allow-list (doc/ramboot.md, "PMIC allow-list"; D38): hal/i2c refuses
 * any write to the PMIC that the stock firmware doesn't make, with one log line.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * The stock firmware writes value to reg on this board for a PMIC with this IDENTIFICATION: its
 * traced values where every type gets the same, the type's own values from the stock's code where
 * they differ (doc/hw/pmic.md facts 24-36). Every identification has a list, as the stock runs
 * with every one (fact 35).
 */
bool hal_pmic_allowed(uint8_t id, uint8_t reg, uint8_t value);

/*
 * While on (hal_pmic_script_write(), under the PMIC lock), any value is allowed for the audio
 * block 0x40-0x5C: the stock audio-routing script makes the write (D85).
 */
void hal_pmic_allow_script(bool on);
