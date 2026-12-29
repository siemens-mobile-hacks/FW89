/* SPDX-License-Identifier: MIT */
#pragma once

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>

#define PLATFORM_USB_SERIAL_SIZE 13
/* 12 hexadecimal digits that tell this phone from others and stay the same over resets and updates.
 * Neither the IMEI nor the Bluetooth address can be worked out from them. False: none. */
bool platform_usb_serial(char serial[PLATFORM_USB_SERIAL_SIZE]);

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

/* From the claim to the release the calling thread sees the files of a sieffs volume as they were at
 * the claim, wherever the phone has moved them. A read fails with ESTALE when the file has to be
 * opened again. */
int usb_volume_claim(const char *mount, bool claim);

#define USB_VOLUME_NAME_MAX 126 /* UTF-16 units of a name on such a volume */

/* Changes of the PC's, for the claiming thread. FROM and PATH start with MOUNT. A file the phone
 * changed too, or that is write-protected, stays, renamed to "name (phone).ext". Returns 1 then, 0,
 * or a negated errno. */
enum usb_change {
	USB_PUT,            /* the complete file FROM becomes PATH, in new folders if needed */
	USB_PUT_PHONE_WINS, /* the phone's stays in its place, and only the PC sees its own */
	USB_REMOVE,
	USB_REMOVE_DIR,
	USB_MAKE_DIR,
	USB_RECASE, /* FROM to PATH, the same but for upper and lower case */
	USB_MARK,   /* only PATH's write protection, as in FLAGS */
};
/* Of the PC's file, for USB_PUT, USB_PUT_PHONE_WINS and USB_MARK. The file at PATH that is replaced
 * hands its protection on, unless the PC took it off. */
#define USB_PROTECTED   1u /* the PC shows it as read-only */
#define USB_UNPROTECTED 2u /* the PC took that mark off: it may be replaced */
#define USB_PCS_OWN     4u /* what is at PATH came from the PC: it may be replaced */
int usb_volume_apply(const char *mount, enum usb_change change, unsigned flags, const char *from, const char *path);

/* The next entry of an open directory, with its size and whether it is write-protected: 1, 0 at the end, or a negated errno. An entry
 * its path doesn't lead to has the type DT_UNKNOWN. */
int usb_volume_entry(int dir, struct dirent *entry, uint32_t *size, bool *is_protected);
