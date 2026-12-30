/* SPDX-License-Identifier: MIT */
/* USB device transport shared by the controller, storage worker and ADB. */
#pragma once

#include <stdbool.h>

/* Single USB worker. A reset invalidates all transfers of the current command. serial may be NULL
 * and must stay valid until usb_stop(). Zero units omits the disk interface. */
bool usb_start(unsigned units, bool adb, const char *serial);
int usb_adb_read(void *data, unsigned capacity);
bool usb_adb_send(const void *data, unsigned size);
void usb_stop(void);
bool usb_configured(void);
unsigned usb_session_id(void);
/* The host gave the phone up with the cable in: SET_CONFIGURATION 0, as Linux's "Safely remove". */
bool usb_deconfigured(void);
/* Wait for control traffic, ADB OUT or the next bulk/cable poll. */
void usb_wait(void);
int usb_command(void *data, unsigned capacity);
bool usb_send(const void *data, unsigned size);
bool usb_receive(void *data, unsigned size);
void usb_stall(void);
