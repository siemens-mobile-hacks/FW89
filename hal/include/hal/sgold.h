/* SPDX-License-Identifier: MIT */
/* S66 diagnostic display. See doc/hw/sgold-s66-peripherals.md. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

bool hal_sgold_display_init(void);
bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride);
bool hal_sgold_light(bool on);
