/* SPDX-License-Identifier: MIT */
#pragma once

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>

/* Single USB worker. A reset invalidates all transfers of the current command. */
bool usb_start(unsigned units);
void usb_stop(void);
bool usb_configured(void);
/* The host gave the phone up with the cable in: SET_CONFIGURATION 0, as Linux's "Safely remove". */
bool usb_deconfigured(void);
/* Wait for a control interrupt or the next bulk/cable poll. */
void usb_wait(void);
int usb_command(void *data, unsigned capacity);
bool usb_send(const void *data, unsigned size);
bool usb_receive(void *data, unsigned size);
void usb_stall(void);

/* From the claim to the release the calling thread sees the files of a sieffs volume as they were at
 * the claim, wherever the phone has moved them. A read fails with ESTALE when the file has to be
 * opened again. */
int usb_volume_claim(const char *mount, bool claim);

#define USB_VOLUME_NAME_MAX 126 /* UTF-16 units of a name on such a volume */

/* Changes of the PC's, for the claiming thread. FROM and PATH start with MOUNT. A file the phone
 * changed too stays, renamed to "name (phone).ext". Returns 1 then, 0, or a negated errno. */
enum usb_change {
	USB_PUT,            /* the complete file FROM becomes PATH, in new folders if needed */
	USB_PUT_PHONE_WINS, /* the phone's stays in its place, and only the PC sees its own */
	USB_REMOVE,
	USB_REMOVE_DIR,
	USB_MAKE_DIR,
	USB_RECASE, /* FROM to PATH, the same but for upper and lower case */
};
int usb_volume_apply(const char *mount, enum usb_change change, const char *from, const char *path);

/* The next entry of an open directory, with its size: 1, 0 at the end, or a negated errno. An entry
 * its path doesn't lead to has the type DT_UNKNOWN. */
int usb_volume_entry(int dir, struct dirent *entry, uint32_t *size);
