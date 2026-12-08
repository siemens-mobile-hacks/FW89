/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* Starts layer 1 and its worker thread: 0 or -errno. */
int l1_start(void);
/* The layer back to idle: the worker stops at its next turn, and no transmitter stays on. */
void l1_stop(void);
/* Requests layer23 sent that the layer's queue had no room for. */
uint32_t l1_dropped(void);
/* The serving cell's level as layer 1 receives it (RXLEV 0 to 63), 0 before any block. */
uint8_t l1_serving_rxlev(void);
/* Prints the traffic with layer23 by message: "telephony: l1 requests ... | indications ...". */
void l1_report(void);
