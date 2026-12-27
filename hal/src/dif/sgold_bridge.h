/* SPDX-License-Identifier: MIT */
/* Words to and from the display bridge, for hal/src/camera/sgold_camera.c, inside a session
 * (hal_sgold_bridge_begin()): 16 bits on the S1D13732, 8 on the S1D13716. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The select high, then low, and RS (data: high). */
void sgold_bridge_select(bool data);
/* A word, and what came back with it (in may be NULL). */
bool sgold_bridge_exchange(uint16_t out, uint16_t *in);
void sgold_bridge_release(void);
/* The S1D13716's reset as its stock's wake gives it (A126D0D4). */
void sgold_bridge_reset(void);
