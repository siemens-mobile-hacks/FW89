/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Single USB worker. A reset invalidates all transfers of the current command. */
bool usb_start(unsigned units);
void usb_stop(void);
bool usb_configured(void);
/* Wait for a control interrupt or the next bulk/cable poll. */
void usb_wait(void);
int usb_command(void *data, unsigned capacity);
bool usb_send(const void *data, unsigned size);
bool usb_receive(void *data, unsigned size);
void usb_stall(void);

/* Exclusive sieffs access for the calling thread until release. */
int usb_volume_claim(const char *mount, bool claim);
