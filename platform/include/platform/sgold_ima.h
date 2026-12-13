/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* S66 only, after successful dsp_init(). One owner serializes start/stop.
 * The callback supplies a ready 20 ms, 16 kHz mono packet or NULL at EOF.
 * It runs for priming and in IRQ context and must never block. Each pointer
 * remains valid through the next callback or stop. Always stop after EOF. */
typedef const uint16_t *(*sgold_ima_next)(void *arg);
int sgold_ima_start(sgold_ima_next next, void *arg);
int sgold_ima_stop(void);
