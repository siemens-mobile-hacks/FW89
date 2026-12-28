/* SPDX-License-Identifier: MIT */
/*
 * The accessory connector (doc/hw/accessory.md): what is plugged in, from the levels of its
 * lines. The callers poll; plugging and unplugging also interrupt, because the UART has to give up
 * AC_TX and AC_RX while a headset is in, as in the stocks (facts 14-16).
 *
 * Some codes have lines that follow AC_TX, which the console UART owns; they are matched with
 * AC_TX's level as read. Codes are the emulator's board model and the stock's own table
 * (doc/hw/accessory.md facts 2-4, 8, 11); real phones are an open question.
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

/* Sets AC_CTS, AC_RTS and AC_DCD as inputs and starts to follow what is plugged in. */
void accessory_init(void);
/* Debug images' tests type at the console with a headset in: from now on it keeps AC_TX and AC_RX. SGOLD2
 * only. */
void accessory_keep_uart(void);
/* The line levels, ACCESSORY_* bits. */
uint32_t accessory_lines(void);
enum accessory_kind accessory_detect(void);

/* While the headset the last accessory_detect() found is in, only its own lines count, as in the
   stock: its button changes the others and must not look like another accessory. Not for a headset
   last looked at long ago: another accessory may have taken its place. */
enum accessory_headset {
	ACCESSORY_HEADSET_GONE,
	ACCESSORY_HEADSET_IN,
	ACCESSORY_HEADSET_PRESSED, /* in, its button held down */
};
enum accessory_headset accessory_headset(void);

/* Which headset the last accessory_detect() found: their audio routes differ. The mono headset reads
 * as the music cable while AC_TX is high and as the stereo headset while it is low, so the first
 * call after a headset came in may hold AC_TX high and low for 10 ms each, as the stock does with
 * every accessory. For one thread. */
enum accessory_headset_type {
	ACCESSORY_STEREO_HEADSET,
	ACCESSORY_MONO_HEADSET,
	ACCESSORY_MUSIC_CABLE,
};
enum accessory_headset_type accessory_headset_type(void);

/* Whether the stock would keep the motor off for what is plugged in: a charger, a cable or another
   accessory it knows, but no headset (doc/hw/vibra.md, "Accessory lock"). */
bool accessory_vibra_locked(void);

/* Whether an accessory that talks on the UART is plugged in: the data cable, the USB cable, the
   boot box, or an unknown one that holds AC_RX high as an idle transmitter does. The SCCU sleep
   waits while one is, as the stock's does (doc/hw/clocks.md fact 38; platform/cpu.h). It counts as
   gone after 100 ms without its code, since characters change the lines. For the idle thread
   only. */
bool accessory_uart_peer(void);

/* Sample only before handover, while the UART side of the switch is connected. */
enum accessory_usb_path {
	ACCESSORY_USB_WAIT,      /* not a USB cable (S75, SGOLD phones), or a serial one */
	ACCESSORY_USB_CANDIDATE, /* a USB cable, or on the other phones a serial one */
	ACCESSORY_USB_UNKNOWN,   /* no cable's code; never on the S75 and the SGOLD phones */
};
enum accessory_usb_path accessory_usb_sample(uint32_t lines);
/* Whether a USB plug ties UART RX to TX while the serial switch is on. */
bool accessory_usb_loopback(void);
/* Tells a candidate from a serial cable (doc/hw/accessory.md fact 12). Holds AC_TX low for 10 ms: the
 * console must be quiet, and a peer on a serial cable sees a break. */
bool accessory_usb_confirm(void);
/* From here to its end the USB controller drives the connector's lines: nothing may look for an
 * accessory on them. */
void accessory_usb_session(bool on);
