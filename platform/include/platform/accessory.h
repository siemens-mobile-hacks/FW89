/* SPDX-License-Identifier: MIT */
/*
 * The accessory connector (doc/hw/accessory.md): what is plugged in, from the levels of its
 * lines. There is no detect interrupt; audiod polls accessory_detect().
 *
 * Some codes have lines that follow AC_TX, which the console UART owns; they are matched with
 * AC_TX's level as read. Codes are the emulator's board model (doc/hw/accessory.md facts 2-4);
 * real phones are an open question.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum accessory_kind {
	ACCESSORY_NONE,
	ACCESSORY_HEADSET, /* audio goes to the headset (stereo or mono headset, music cable) */
	ACCESSORY_OTHER,   /* a data cable, charger or anything else */
};

#define ACCESSORY_RX  0x1u
#define ACCESSORY_CTS 0x2u
#define ACCESSORY_RTS 0x4u
#define ACCESSORY_DCD 0x8u
#define ACCESSORY_TX  0x10u

/* Sets AC_CTS, AC_RTS and AC_DCD as GPIO inputs (FW89 doesn't use them otherwise). */
void accessory_init(void);
/* The line levels, ACCESSORY_* bits. */
uint32_t accessory_lines(void);
enum accessory_kind accessory_detect(void);
/* Whether the lines match a code whose accessory talks on the UART: the data cable, the USB
   cable, the boot box. The SCCU sleep waits while one is plugged in, as the stock's does
   (doc/hw/clocks.md fact 38; platform/cpu.h). */
bool accessory_uart_peer(void);

/* Sample only before handover, while the UART side of the switch is connected. */
enum accessory_usb_path {
	ACCESSORY_USB_DEDICATED,
	ACCESSORY_USB_WAIT,
	ACCESSORY_USB_CANDIDATE,
};
enum accessory_usb_path accessory_usb_sample(void);
