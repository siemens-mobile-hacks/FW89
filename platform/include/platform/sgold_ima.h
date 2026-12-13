/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* S66 only, after successful dsp_init(). One owner supplies complete
 * 16 kHz mono packets. Writes block when the bounded queue is full.
 * Stop drains queued audio, then closes the mono route. */
int sgold_ima_write(const uint16_t packet[96]);
int sgold_ima_stop(void);
