/* SPDX-License-Identifier: MIT */
/*
 * The USB drive a PC sees, for FW89's own USB app (apps/usb). Not part of the SDK's table of
 * exports, like the other headers here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum fw89_usb_phase {
	FW89_USB_OFF,          /* no cable, or no PC at its other end */
	FW89_USB_LISTING,      /* the files are being listed for the PC */
	FW89_USB_CONNECTED,
	FW89_USB_FINISHING,    /* told to disconnect: the PC is still writing */
	FW89_USB_SAVING,       /* what the PC wrote goes into the phone's files */
	FW89_USB_RECONNECTING, /* synced: waiting for the PC to see the disks again */
	FW89_USB_DISCONNECTED, /* cable present, both functions off */
	FW89_USB_ADB, /* ADB only */
};

struct fw89_usb {
	bool has_adb, adb, disks;
	uint8_t phase;   /* enum fw89_usb_phase */
	uint8_t percent; /* LISTING, SAVING */
	uint32_t files;  /* listed */
	uint64_t read, written, unsaved; /* bytes; by the PC, since the cable went in */
};

void fw89_usb_get(struct fw89_usb *out);
/* A PC has the card's slot, with or without a card in it: it isn't mounted meanwhile, unless a file on
   it was open. */
static inline bool fw89_usb_has_card(void) {
	struct fw89_usb usb;
	fw89_usb_get(&usb);
	return usb.disks && usb.phase != FW89_USB_OFF && usb.phase != FW89_USB_DISCONNECTED &&
	       usb.phase != FW89_USB_ADB;
}
int fw89_usb_adb(bool on);
int fw89_usb_share(void);
/* Stop sharing disks after saving writes. */
int fw89_usb_disconnect(void);
/* Saves and connects again: the PC sees the files as they are now. */
int fw89_usb_sync(void);
