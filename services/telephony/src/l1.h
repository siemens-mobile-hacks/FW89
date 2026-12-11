/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Starts layer 1 and its worker thread, and waits for the layer's answer: 0, or -errno when
 * it refused. */
int l1_start(void);
/* The layer back to idle: the worker stops at its next turn, and no transmitter stays on. */
void l1_stop(void);
/* fw89 radio off|on: layer 1 stopped (no receive, no transmit) or started again under the
 * running stack, within about a second. 0, -ENOTCONN when the layer never started, -EIO when it
 * did not switch (on: the layer refused to start again; the radio stays off). */
int l1_radio(bool on);
bool l1_radio_on(void);
/* Requests layer23 sent that the layer's queue had no room for. */
uint32_t l1_dropped(void);
/* Prints the traffic with layer23 by message: "telephony: l1 requests ... | indications ...". */
void l1_report(void);
