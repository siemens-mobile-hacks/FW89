/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

#define SGOLD_LEVELS 29u
/* The phone's voltages for 100, 95 ... 10, 9 ... 0 % (fw89_board.level_mv), NULL for the S66's, which
 * every SGOLD phone but the ME75 has. */
void sgold_gauge_use(const uint16_t *level_mv);
/* The stock's level for a voltage at rest, without its history (doc/hw/sgold-s66-power.md). */
uint8_t sgold_percent(int mv);
